// 数MBのBLOBを長い16進文字列にせず、小さい作業バッファで読む。
// 更新はSQLiteの通常のUPDATEで行い、CHECK・トリガー・トランザクションを尊重する。
#pragma once
#include <charconv>
namespace blob_region {
constexpr int maxChunk = 16384;
constexpr int maxPatchedCell = 16*1024*1024;

static string quoteName(const string& name){
    check(!name.empty() && name.size()<=255,"テーブル・列の名前は1〜255バイトです");
    string quoted="\"";
    for(char c:name){ if(c=='"') quoted+='"'; quoted+=c; }
    return quoted+'"';
}
static sqlite3_int64 idOf(const Value& v){
    if(v.type!=VALUE_STRING){
        double n=num(v);
        check(trunc(n)==n && abs(n)<=9007199254740991.0,"正確な整数または10進文字列でrowidを指定してください");
        return static_cast<sqlite3_int64>(n);
    }
    auto s=str(v);
    sqlite3_int64 out=0;
    const char* begin=s.data();
    const char* end=begin+s.size();
    auto r=from_chars(begin,end,out);
    check(r.ec==errc{} && r.ptr==end,"rowidの形式または範囲が不正です");
    return out;
}
static void ok(sqlite3* db,int rc){ if(rc!=SQLITE_OK) sqliteFailure(db); }
static void bindName(sqlite3* db,sqlite3_stmt* st,int n,const string& s){
    ok(db,sqlite3_bind_text(st,n,s.c_str(),int(s.size()),SQLITE_TRANSIENT));
}
struct Target {
    string table,column,ref,field,row;
    sqlite3_int64 id;
    int size;
    Statement match{nullptr,sqlite3_finalize};

    Target(sqlite3* db,Args a): table(str(a[1])),column(str(a[2])),
        ref("main."+quoteName(table)),field(quoteName(column)),id(idOf(a[3])),size(0){
        // sqlite3_blob_openは隠しrowidを使う。通常列の同名エイリアスを誤って指さないようにする。
        auto cols=prepare(db,"SELECT name FROM pragma_table_xinfo(?1,'main')");
        bindName(db,cols.get(),1,table);
        const char* aliases[]={"_rowid_","rowid","oid"};
        bool shadow[3]={false,false,false}, found=false;
        int rc;
        while((rc=sqlite3_step(cols.get()))==SQLITE_ROW){
            auto name=reinterpret_cast<const char*>(sqlite3_column_text(cols.get(),0));
            if(!name) sqliteFailure(db);
            if(sqlite3_stricmp(name,column.c_str())==0) found=true;
            for(int i=0;i<3;i++) if(sqlite3_stricmp(name,aliases[i])==0) shadow[i]=true;
        }
        if(rc!=SQLITE_DONE) sqliteFailure(db);
        check(found,"テーブルに対象列がありません");
        for(int i=0;i<3;i++) if(!shadow[i]){row=aliases[i];break;}
        check(!row.empty(),"隠しrowidを特定できません");
        match=prepare(db,"SELECT typeof("+field+"),CASE WHEN typeof("+field+")='blob' THEN length("+field+") END FROM "+ref+" WHERE "+row+"=?1");
        ok(db,sqlite3_bind_int64(match.get(),1,id));
        rc=sqlite3_step(match.get());
        if(rc!=SQLITE_ROW && rc!=SQLITE_DONE) sqliteFailure(db);
        check(rc==SQLITE_ROW,"指定の行がありません");
        auto kind=reinterpret_cast<const char*>(sqlite3_column_text(match.get(),0));
        check(kind && strcmp(kind,"blob")==0,"格納型がBLOBの値にのみ対応します");
        size=sqlite3_column_int(match.get(),1);
        // SELECTを開いたままblob_openすることで、読取専用呼出しも同じスナップショットを参照する。
    }
    void range(int offset,int count) const {
        check(offset<=size && count<=size-offset,"BLOB領域が範囲外です");
    }
};
static Value read(int,Args a){
    auto* db=ready(a[0]);
    Deadline timer(dbs.get(a[0]));
    int offset=integer(a[4]),count=integer(a[5],0,maxChunk);
    Target t(db,a);
    t.range(offset,count);
    sqlite3_blob* raw=nullptr;
    int rc=sqlite3_blob_open(db,"main",t.table.c_str(),t.column.c_str(),t.id,0,&raw);
    unique_ptr<sqlite3_blob,decltype(&sqlite3_blob_close)> handle(raw,sqlite3_blob_close);
    ok(db,rc);
    vector<unsigned char> data(count);
    if(count) ok(db,sqlite3_blob_read(raw,data.data(),count,offset));
    auto chunk=hajimu_array();
    for(auto b:data) hajimu_array_push(&chunk,hajimu_number(b));
    auto out=hajimu_array();
    hajimu_array_push(&out,hajimu_number(t.size));
    hajimu_array_push(&out,chunk);
    return out;
}
static Value patch(int,Args a){
    auto* db=ready(a[0]);
    check(inTransaction(db),"BLOB更新を開始する前にbeginしてください");
    Deadline timer(dbs.get(a[0]));
    int offset=integer(a[4]), count=len(a[5]);
    check(count>0 && count<=maxChunk,"更新は1〜16384バイトで指定してください");
    string bytes=bytesOf(a[5]);
    Target t(db,a);
    t.range(offset,count);
    check(t.size<=maxPatchedCell,"更新対象のBLOB全体は16MiBまでです");
    t.match.reset();
    // 増減させず部分だけを置換。直接のblob_writeでは走らないUPDATEトリガーも有効にする。
    auto stmt=prepare(db,"UPDATE "+t.ref+" SET "+t.field+"=CAST(substr("+t.field+
        ",1,?1)||?2||substr("+t.field+",?3) AS BLOB) WHERE "+t.row+"=?4");
    ok(db,sqlite3_bind_int(stmt.get(),1,offset));
    ok(db,sqlite3_bind_blob(stmt.get(),2,bytes.data(),count,SQLITE_TRANSIENT));
    ok(db,sqlite3_bind_int(stmt.get(),3,offset+count+1));
    ok(db,sqlite3_bind_int64(stmt.get(),4,t.id));
    if(sqlite3_step(stmt.get())!=SQLITE_DONE) sqliteFailure(db);
    check(sqlite3_changes(db)==1,"更新が適用されませんでした");
    return hajimu_bool(true);
}
}
