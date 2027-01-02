#include "db.hpp"
#include <sqlite3.h>
#include <variant>
#include <chrono>
#include <filesystem>
#include "files.hpp"

struct Connection {
    shared_ptr<sqlite3> db;
    int timeout=0;
    sqlite3* get() const{return db.get();}
};
static Handles<Connection> dbs;
DB_CONNECTION

// Scope the progress callback to active work, never to idle time between fetches.
class Deadline {
    using Clock=chrono::steady_clock;
    sqlite3* db;
    Clock::time_point end;
    static int expired(void* arg){
        return Clock::now()>=static_cast<Deadline*>(arg)->end;
    }
public:
    explicit Deadline(const Connection& conn):db(conn.timeout?conn.get():nullptr){
        if(db){
            end=Clock::now()+chrono::milliseconds(conn.timeout);
            sqlite3_progress_handler(db,500,expired,this);
        }
    }
    Deadline(const Deadline&)=delete;
    ~Deadline(){if(db) sqlite3_progress_handler(db,0,nullptr,nullptr);}
};
static Value queryTimeout(int,Args a){
    ready(a[0]);
    dbs.get(a[0]).timeout=integer(a[1],0,3600000);
    return hajimu_bool(true);
}
[[noreturn]] static void sqliteFailure(sqlite3* db){
    int code=sqlite3_extended_errcode(db);
    string kind="sql";
    switch(code&255){
    case SQLITE_CONSTRAINT: kind="constraint";break;
    case SQLITE_BUSY: case SQLITE_LOCKED: kind="busy";break;
    case SQLITE_READONLY: case SQLITE_AUTH: case SQLITE_PERM: kind="permission";break;
    case SQLITE_CANTOPEN: case SQLITE_IOERR: case SQLITE_FULL: kind="io";break;
    case SQLITE_INTERRUPT: kind="cancelled";break;
    }
    fail(kind,sqlite3_errmsg(db),to_string(code));
}
static bool inTransaction(sqlite3* db){return !sqlite3_get_autocommit(db);}
static void control(sqlite3* db,const string& sql){
    if(sqlite3_exec(db,sql.c_str(),nullptr,nullptr,nullptr)!=SQLITE_OK)
        sqliteFailure(db);
}
DB_TRANSACTIONS
DB_POINTS

template<bool readOnly> static Value openDb(int,Args a){
    sqlite3* raw=nullptr;
    int flags=readOnly?SQLITE_OPEN_READONLY:(SQLITE_OPEN_READWRITE|SQLITE_OPEN_CREATE);
    int rc=sqlite3_open_v2(str(a[0]).c_str(),&raw,flags,nullptr);
    shared_ptr<sqlite3> db(raw,sqlite3_close_v2);
    if(rc!=SQLITE_OK) sqliteFailure(raw);
    sqlite3_busy_timeout(raw,3000);
    control(raw,"PRAGMA foreign_keys=ON");
    if(readOnly) control(raw,"PRAGMA query_only=ON");
    return dbs.add({db});
}

static Value timeoutMs(int,Args a){
    auto db=ready(a[0]);
    check(sqlite3_busy_timeout(db,integer(a[1],0,3600000))==SQLITE_OK,"待機時間設定失敗");
    return hajimu_bool(true);
}

using Statement=unique_ptr<sqlite3_stmt,decltype(&sqlite3_finalize)>;
static Statement prepare(sqlite3* db,const string& sql){
    sqlite3_stmt* s=nullptr;
    const char* tail=nullptr;
    int rc=sqlite3_prepare_v2(db,sql.c_str(),-1,&s,&tail);
    Statement guard(s,sqlite3_finalize);
    if(rc!=SQLITE_OK) sqliteFailure(db);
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
        if(rc!=SQLITE_OK) sqliteFailure(db);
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
static vector<string> labels(sqlite3_stmt* s){
    vector<string> names;
    for(int i=0;i<sqlite3_column_count(s);++i){
        auto name=sqlite3_column_name(s,i);
        if(!name) sqliteFailure(sqlite3_db_handle(s));
        names.emplace_back(name);
    }
    return names;
}
using Rows=vector<vector<Cell>>;
static Value readRows(sqlite3_stmt* s,int limit,bool& done){
    Rows rows;
    while(!done && (limit==0 || int(rows.size())<limit)){
        int rc=sqlite3_step(s);
        if(rc==SQLITE_DONE){done=true;break;}
        if(rc!=SQLITE_ROW) sqliteFailure(sqlite3_db_handle(s));
        rows.emplace_back();
        for(int i=0;i<sqlite3_column_count(s);++i) rows.back().push_back(readCell(s,i));
    }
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
    return out;
}
struct SqlCursor:Cursor {
    Connection db;
    Statement stmt;
    bool done=false;
    explicit SqlCursor(Args a):Cursor(a[0]),db(dbs.get(a[0])),stmt(prepare(ready(a[0]),selectOnly(a))){
        bindRow(stmt.get(),a[2]);
        names=labels(stmt.get());
    }
    Value fetch(int count) override{Deadline timer(db);return readRows(stmt.get(),count,done);}
};
static Value openCursor(int,Args a){return registerCursor(make_unique<SqlCursor>(a));}
static Value columns(int,Args a){return columnNames(SqlCursor(a).names);}
template<bool info> static Value query(int argc,Args a){
    auto db=ready(a[0]);
    Deadline timer(dbs.get(a[0]));
    auto stmt=prepare(db,querySql(argc,a));
    auto s=stmt.get();
    bindRow(s,a[2]);
    int before=sqlite3_total_changes(db);
    bool done=false;
    auto out=readRows(s,0,done);
    return info?resultInfo(labels(s),out,before==sqlite3_total_changes(db)?0:sqlite3_changes(db)):out;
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
        if(rc!=SQLITE_DONE) sqliteFailure(db);
    }
}
static Value exportCsv(int,Args a){
    auto db=ready(a[0]);
    Deadline timer(dbs.get(a[0]));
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
    if(rc!=SQLITE_DONE) sqliteFailure(db);
    file.finish();
    return hajimu_number(count);
}
static Value many(int,Args a){
    auto db=ready(a[0]);
    Deadline timer(dbs.get(a[0]));
    auto stmt=prepare(db,str(a[1]));
    auto s=stmt.get();
    check(!sqlite3_column_count(s),"一括実行ではRETURNINGを使用できません");
    return batch(db,a,[&](const Value& row){
        sqlite3_reset(s);
        bindRow(s,row);
        if(sqlite3_step(s)!=SQLITE_DONE) sqliteFailure(db);
        return sqlite3_changes(db);
    });
}
static Value lastId(int,Args a){
    auto n=sqlite3_last_insert_rowid(ready(a[0]));
    return abs(double(n))<9007199254740992.0?hajimu_number(n):textValue(to_string(n));
}
// WALを含む一貫したスナップショットを作り、既存のファイルは置換しない。
static Value backupDb(int,Args a){
    auto source=ready(a[0]);
    if(inTransaction(source)) fail("transaction","バックアップ前にトランザクションを終了してください");
    string path=str(a[1]);
    string temp=(std::filesystem::u8path(path).parent_path()/".hajimu-db-XXXXXX").u8string();
    int fd=createTemp(temp);
    checkIO(fd>=0,"一時ファイルを作成できません");
    close(fd);
    try{
        sqlite3* raw=nullptr;
        int rc=sqlite3_open_v2(temp.c_str(),&raw,SQLITE_OPEN_READWRITE,nullptr);
        shared_ptr<sqlite3> dest(raw,sqlite3_close_v2);
        if(rc!=SQLITE_OK) sqliteFailure(raw);
        auto copy=sqlite3_backup_init(raw,"main",source,"main");
        if(!copy) sqliteFailure(raw);
        int step=sqlite3_backup_step(copy,-1);
        rc=sqlite3_backup_finish(copy);
        if(step!=SQLITE_DONE || rc!=SQLITE_OK) sqliteFailure(raw);
        dest.reset();
        checkIO(publishTemp(temp,path,false),"保存先が既に存在するか作成できません");
    } catch(...){
        removeTemp(temp);
        throw;
    }
    removeTemp(temp);
    return hajimu_bool(true);
}
static int version(sqlite3* db){
    auto exists=prepare(db,"SELECT 1 FROM main.sqlite_master WHERE type='table' AND name='_hajimu_migrations'");
    int rc=sqlite3_step(exists.get());
    if(rc==SQLITE_DONE) return 0;
    if(rc!=SQLITE_ROW) sqliteFailure(db);
    auto stmt=prepare(db,"SELECT count(*), coalesce(max(version),0) FROM main._hajimu_migrations");
    if(sqlite3_step(stmt.get())!=SQLITE_ROW) sqliteFailure(db);
    int current=sqlite3_column_int(stmt.get(),1);
    if(sqlite3_column_int(stmt.get(),0)!=current) fail("migration","履歴が連続していません");
    return current;
}
static Value migrationVersion(int,Args a){
    return hajimu_number(version(ready(a[0])));
}

// SQLite parses the statement, including comments and trigger bodies.
static int authorizeMigration(void*,int op,const char* first,const char* second,const char* schema,const char*){
    auto reserved=[](const char* s){return s && sqlite3_stricmp(s,"_hajimu_migrations")==0;};
    if(op==SQLITE_TRANSACTION || op==SQLITE_SAVEPOINT || op==SQLITE_ATTACH ||
       op==SQLITE_DETACH || op==SQLITE_PRAGMA || reserved(first) || reserved(second))
        return SQLITE_DENY;
    if(op==SQLITE_ALTER_TABLE && first && sqlite3_stricmp(first,"main")) return SQLITE_DENY;
    if(schema && sqlite3_stricmp(schema,"main") && op!=SQLITE_READ && op!=SQLITE_SELECT){
        // ALTER TABLE may update SQLite's own temporary schema metadata.
        if(op!=SQLITE_UPDATE || sqlite3_stricmp(schema,"temp") || !first ||
           sqlite3_stricmp(first,"sqlite_temp_master")) return SQLITE_DENY;
    }
    return SQLITE_OK;
}
static void applySteps(sqlite3* db,const vector<string>& steps){
    if(sqlite3_set_authorizer(db,authorizeMigration,nullptr)!=SQLITE_OK) sqliteFailure(db);
    struct Clear {
        sqlite3* db;
        ~Clear(){sqlite3_set_authorizer(db,nullptr,nullptr);}
    } clear{db};
    for(auto& sql:steps){
        auto stmt=prepare(db,sql);
        check(!sqlite3_bind_parameter_count(stmt.get()) && !sqlite3_column_count(stmt.get()),
              "移行SQLにパラメータや結果列は指定できません");
        if(sqlite3_step(stmt.get())!=SQLITE_DONE) sqliteFailure(db);
    }
}
static Value migrate(int,Args a){
    auto db=ready(a[0]);
    if(inTransaction(db)) fail("transaction","移行前に取引を終了してください");
    int target=integer(a[1],1);
    vector<string> steps;
    string script;
    check(len(a[2])>0,"移行SQLがありません");
    for(int i=0;i<len(a[2]);i++){
        auto sql=str(at(a[2],i));
        script+=to_string(sql.size())+":"+sql;
        steps.push_back(std::move(sql));
    }
    control(db,"BEGIN IMMEDIATE");
    try{
        Deadline timer(dbs.get(a[0]));
        control(db,"CREATE TABLE IF NOT EXISTS main._hajimu_migrations("
                   "version INTEGER PRIMARY KEY CHECK(version>0), script TEXT NOT NULL,"
                   "applied_at TEXT NOT NULL DEFAULT CURRENT_TIMESTAMP)");
        int current=version(db);
        if(target<=current){
            auto old=prepare(db,"SELECT script FROM main._hajimu_migrations WHERE version=?");
            sqlite3_bind_int(old.get(),1,target);
            int rc=sqlite3_step(old.get());
            if(rc!=SQLITE_ROW && rc!=SQLITE_DONE) sqliteFailure(db);
            if(rc!=SQLITE_ROW || readCell(old.get(),0)!=Cell(script))
                fail("migration","適用済みの移行SQLと一致しません");
        }else{
            if(target-1!=current) fail("migration","次の連続した版を指定してください");
            applySteps(db,steps);
            auto record=prepare(db,"INSERT INTO main._hajimu_migrations(version,script) VALUES(?,?)");
            sqlite3_bind_int(record.get(),1,target);
            if(sqlite3_bind_text(record.get(),2,script.c_str(),-1,SQLITE_TRANSIENT)!=SQLITE_OK ||
               sqlite3_step(record.get())!=SQLITE_DONE) sqliteFailure(db);
            if(sqlite3_changes(db)!=1) fail("migration","履歴の記録に失敗しました");
            current=target;
        }
        control(db,"COMMIT");
        return hajimu_number(current);
    }catch(...){
        if(inTransaction(db)) control(db,"ROLLBACK");
        throw;
    }
}
#include "blob_region.hpp"
#include "read_snapshot.hpp"
PLUGIN("hajimu_sqlite",
       API("読取時点を固定","begin_read_snapshot",beginReadSnapshot,1),
       API("BLOB領域読込","blob_read_range",blob_region::read,6),
       API("BLOB領域更新","blob_patch_range",blob_region::patch,6),API("実行時間制限","query_timeout",queryTimeout,2),
       API("移行版","migration_version",migrationVersion,1),API("移行","migrate",migrate,3),
       API("バックアップ","backup",backupDb,2),
       API("開く","open",openDb<false>,1),API("読取専用","open_readonly",openDb<true>,1),
       API("最終ID","last_id",lastId,1),DB_API)
