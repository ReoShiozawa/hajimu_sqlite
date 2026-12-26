#include "db.hpp"
#include <sqlite3.h>
#include <variant>
#include <filesystem>
#include "files.hpp"

static Handles<shared_ptr<sqlite3>> dbs;
static bool inTransaction(sqlite3* db){return !sqlite3_get_autocommit(db);}
static void control(sqlite3* db,const string& sql){
    if(sqlite3_exec(db,sql.c_str(),nullptr,nullptr,nullptr)!=SQLITE_OK)
        throw runtime_error(sqlite3_errmsg(db));
}
DB_TRANSACTIONS

template<bool readOnly> static Value openDb(int,Args a){
    sqlite3* raw=nullptr;
    int flags=readOnly?SQLITE_OPEN_READONLY:(SQLITE_OPEN_READWRITE|SQLITE_OPEN_CREATE);
    int rc=sqlite3_open_v2(str(a[0]).c_str(),&raw,flags,nullptr);
    shared_ptr<sqlite3> db(raw,sqlite3_close_v2);
    check(rc==SQLITE_OK,sqlite3_errmsg(raw));
    sqlite3_busy_timeout(raw,3000);
    control(raw,"PRAGMA foreign_keys=ON");
    if(readOnly) control(raw,"PRAGMA query_only=ON");
    return dbs.add(db);
}
static Value closeDb(int,Args a){return dbs.close(a[0]);}
static Value timeoutMs(int,Args a){
    auto db=dbs.get(a[0]).get();
    check(sqlite3_busy_timeout(db,integer(a[1],0,3600000))==SQLITE_OK,"待機時間設定失敗");
    return hajimu_bool(true);
}

using Statement=unique_ptr<sqlite3_stmt,decltype(&sqlite3_finalize)>;
static Statement prepare(sqlite3* db,const string& sql){
    sqlite3_stmt* s=nullptr;
    const char* tail=nullptr;
    int rc=sqlite3_prepare_v2(db,sql.c_str(),-1,&s,&tail);
    Statement guard(s,sqlite3_finalize);
    check(rc==SQLITE_OK,sqlite3_errmsg(db));
    check(s && !tail[strspn(tail," \t\r\n")],"SQLは1文ずつ指定してください");
    return guard;
}
static void bindRow(sqlite3_stmt* s,const Value& params){
    auto db=sqlite3_db_handle(s);
    int rc;
    check(len(params)==sqlite3_bind_parameter_count(s),"引数の個数が一致しません");
    for(int i=1;i<=len(params);++i){
        auto& v=at(params,i-1);
        switch(v.type){
        case VALUE_NULL: rc=sqlite3_bind_null(s,i);break;
        case VALUE_BOOL: rc=sqlite3_bind_int(s,i,v.boolean);break;
        case VALUE_ARRAY:{
            auto data=bytesOf(v);
            rc=sqlite3_bind_blob(s,i,data.c_str(),int(data.size()),SQLITE_TRANSIENT);
            break;}
        case VALUE_NUMBER:{
            double x=num(v);
            rc=trunc(x)==x && abs(x)<9007199254740992.0 ? sqlite3_bind_int64(s,i,x):sqlite3_bind_double(s,i,x);
            break;}
        default: rc=sqlite3_bind_text(s,i,str(v).c_str(),-1,SQLITE_TRANSIENT);
        }
        if(rc!=SQLITE_OK) throw runtime_error(sqlite3_errmsg(db));
    }
}

// SQLiteの実数は文字列を経由せずに読み、整数の精度が落ちる場合だけ文字列にする。
using Cell=variant<monostate,double,string>;
static Cell readCell(sqlite3_stmt* s,int i){
    switch(sqlite3_column_type(s,i)){
    case SQLITE_NULL: return monostate{};
    case SQLITE_FLOAT: return sqlite3_column_double(s,i);
    case SQLITE_INTEGER:{
        auto x=sqlite3_column_int64(s,i);
        if(x>=9007199254740992LL || x<=-9007199254740992LL) return to_string(x);
        return double(x);
    }
    case SQLITE_BLOB:{
        auto data=sqlite3_column_blob(s,i);
        int n=sqlite3_column_bytes(s,i);
        check(data || n==0,"BLOB取得失敗");
        return hexOf(data,n);
    }
    default:{
        auto p=sqlite3_column_text(s,i);
        check(p,"テキスト変換失敗");
        string v((const char*)p,sqlite3_column_bytes(s,i));
        check(v.find('\0')==string::npos,"NULを含むデータです");
        return v;
    }}
}
template<bool info> static Value query(int argc,Args a){
    auto db=dbs.get(a[0]).get();
    auto stmt=prepare(db,querySql(argc,a));
    auto s=stmt.get();
    bindRow(s,a[2]);
    int before=sqlite3_total_changes(db);
    vector<vector<Cell>> rows;
    int rc;
    while((rc=sqlite3_step(s))==SQLITE_ROW){
        rows.emplace_back();
        for(int i=0;i<sqlite3_column_count(s);++i) rows.back().push_back(readCell(s,i));
    }
    check(rc==SQLITE_DONE,sqlite3_errmsg(db));
    vector<string> names;
    if(info) for(int i=0;i<sqlite3_column_count(s);++i) names.emplace_back(sqlite3_column_name(s,i));
    auto out=hajimu_array();
    for(auto& row:rows){
        auto r=hajimu_array();
        for(auto& cell:row){
            auto v=hajimu_null();
            if(auto number=get_if<double>(&cell)) v=hajimu_number(*number);
            if(auto text=get_if<string>(&cell)) v=textValue(*text);
            hajimu_array_push(&r,v);
        }
        hajimu_array_push(&out,r);
    }
    return info?resultInfo(names,out,before==sqlite3_total_changes(db)?0:sqlite3_changes(db)):out;
}
// Publishing a CSV uses atomic replacement. Never replace a database this
// plugin currently has open, including attached DBs and their journal files.
static bool sameFileOrName(const std::filesystem::path& a,const std::filesystem::path& b){
    namespace fs=std::filesystem;
    std::error_code ec;
    if(fs::equivalent(a,b,ec)) return true; // also covers hard links
    return fs::weakly_canonical(fs::absolute(a))==fs::weakly_canonical(fs::absolute(b));
}
static void protectOpenDatabases(const string& output){
    namespace fs=std::filesystem;
    auto dest=fs::u8path(output);
    for(const auto& entry:dbs.objects){
        auto db=entry.second.get();
        auto list=prepare(db,"PRAGMA database_list");
        int rc;
        while((rc=sqlite3_step(list.get()))==SQLITE_ROW){
            const char* filename=(const char*)sqlite3_column_text(list.get(),2);
            if(!filename || !*filename) continue; // memory or temp
            for(const char* suffix:{"","-journal","-wal","-shm"}){
                check(!sameFileOrName(dest,fs::u8path(string(filename)+suffix)),
                      "CSV保存先は開いているDB・ジャーナル以外を指定してください");
            }
        }
        check(rc==SQLITE_DONE,sqlite3_errmsg(db));
    }
}
static Value exportCsv(int,Args a){
    auto db=dbs.get(a[0]).get();
    auto stmt=prepare(db,selectOnly(a));
    auto s=stmt.get();
    bindRow(s,a[2]);
    auto path=str(a[3]);
    protectOpenDatabases(path);
    Csv file(path);
    int cols=sqlite3_column_count(s);
    for(int i=0;i<cols;i++) file.field(sqlite3_column_name(s,i));
    file.endRow();
    double count=0;
    int rc;
    while((rc=sqlite3_step(s))==SQLITE_ROW){
        for(int i=0;i<cols;i++){
            int type=sqlite3_column_type(s,i);
            if(type==SQLITE_BLOB) throw runtime_error("CSVではhex()を使用してください");
            auto p=(const char*)sqlite3_column_text(s,i);
            if(type!=SQLITE_NULL && (!p || strlen(p)!=size_t(sqlite3_column_bytes(s,i))))
                throw runtime_error("CSVに変換できない値です");
            file.field(p);
        }
        file.endRow();
        count++;
    }
    check(rc==SQLITE_DONE,sqlite3_errmsg(db));
    file.finish();
    return hajimu_number(count);
}
static Value many(int,Args a){
    auto db=dbs.get(a[0]).get();
    auto stmt=prepare(db,str(a[1]));
    auto s=stmt.get();
    check(!sqlite3_column_count(s),"一括実行ではRETURNINGを使用できません");
    return batch(db,a,[&](const Value& row){
        sqlite3_reset(s);
        bindRow(s,row);
        if(sqlite3_step(s)!=SQLITE_DONE) throw runtime_error(sqlite3_errmsg(db));
        return sqlite3_changes(db);
    });
}
static Value lastId(int,Args a){
    auto n=sqlite3_last_insert_rowid(dbs.get(a[0]).get());
    return abs(double(n))<9007199254740992.0?hajimu_number(n):textValue(to_string(n));
}
// WALを含む一貫したスナップショットを作り、既存のファイルは置換しない。
static Value backupDb(int,Args a){
    auto source=dbs.get(a[0]).get();
    check(!inTransaction(source),"バックアップ前にトランザクションを終了してください");
    string path=str(a[1]);
    string temp=(std::filesystem::u8path(path).parent_path()/".hajimu-db-XXXXXX").u8string();
    int fd=createTemp(temp);
    check(fd>=0,"一時ファイルを作成できません");
    close(fd);
    try{
        sqlite3* raw=nullptr;
        int rc=sqlite3_open_v2(temp.c_str(),&raw,SQLITE_OPEN_READWRITE,nullptr);
        shared_ptr<sqlite3> dest(raw,sqlite3_close_v2);
        check(rc==SQLITE_OK,sqlite3_errmsg(raw));
        auto copy=sqlite3_backup_init(raw,"main",source,"main");
        check(copy,sqlite3_errmsg(raw));
        int step=sqlite3_backup_step(copy,-1);
        rc=sqlite3_backup_finish(copy);
        check(step==SQLITE_DONE && rc==SQLITE_OK,sqlite3_errmsg(raw));
        dest.reset();
        check(publishTemp(temp,path,false),"保存先が既に存在するか作成できません");
    } catch(...){
        removeTemp(temp);
        throw;
    }
    removeTemp(temp);
    return hajimu_bool(true);
}
PLUGIN("hajimu_sqlite",API("バックアップ","backup",backupDb,2),
       API("開く","open",openDb<false>,1),API("読取専用","open_readonly",openDb<true>,1),
       API("最終ID","last_id",lastId,1),DB_API)
