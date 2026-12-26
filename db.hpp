#pragma once
#define PACKAGE_VERSION "0.3.1"
#include "common.hpp"
#include <cctype>
#include <filesystem>
#include "files.hpp"

// 大量の結果をランタイムの二次元配列に変換せず、一行ずつUTF-8で出力する。
class Csv {
    string target,temp;
    FILE* stream=nullptr;
    bool first=true;
public:
    explicit Csv(const string& path):target(path),
        temp((std::filesystem::u8path(path).parent_path()/".hajimu-csv-XXXXXX").u8string()){
        int fd=createTemp(temp);
        check(fd>=0,"CSV一時ファイル作成失敗");
        stream=fdopen(fd,"wb");
        if(!stream){
            close(fd);
            removeTemp(temp);
            throw runtime_error("CSVファイルを開けません");
        }
    }
    Csv(const Csv&)=delete;
    ~Csv(){
        if(stream) fclose(stream);
        if(!temp.empty()) removeTemp(temp);
    }
    void field(const char* data){
        if(!first) fputc(',',stream);
        first=false;
        if(!data) return;
        fputc('"',stream);
        while(*data){
            if(*data=='"') fputc('"',stream);
            fputc((unsigned char)*data++,stream);
        }
        fputc('"',stream);
    }
    void endRow(){
        first=true;
        fputs("\r\n",stream);
        if(ferror(stream)) throw runtime_error("CSV書き込み失敗");
    }
    void finish(){
        check(fflush(stream)==0 && syncTemp(fileno(stream))==0,"CSV同期失敗");
        int rc=fclose(stream);
        stream=nullptr;
        check(rc==0 && publishTemp(temp,target,true),"CSV置換失敗");
        temp.clear();
    }
};
static string selectOnly(Args a){
    string sql=str(a[1]),verb;
    istringstream input(sql);
    input>>verb;
    for(char& c:verb) c=char(toupper((unsigned char)c));
    check(verb=="SELECT" && sql.find(';')==string::npos,"セミコロンなしのSELECTを指定してください");
    return sql;
}

static string bytesOf(const Value& value){
    string data;
    data.reserve(len(value));
    for(int i=0;i<len(value);i++) data.push_back(char(integer(at(value,i),0,255)));
    return data;
}
static string hexOf(const void* data,size_t n){
    static const char digits[]="0123456789abcdef";
    check(n<=size_t(INT32_MAX-1)/2,"バイナリが大きすぎます");
    string result;
    result.reserve(2*n);
    for(size_t i=0;i<n;i++){
        auto b=static_cast<const unsigned char*>(data)[i];
        result.push_back(digits[b>>4]);
        result.push_back(digits[b&15]);
    }
    return result;
}
static Value resultInfo(const vector<string>& columns,Value rows,double count){
    auto names=hajimu_array(), result=hajimu_array();
    for(auto& name:columns) hajimu_array_push(&names,textValue(name));
    hajimu_array_push(&result,names);
    hajimu_array_push(&result,rows);
    hajimu_array_push(&result,hajimu_number(count));
    return result;
}

// 明示的なトランザクションを暗黙に確定・破棄しない。
template<class DB> static Value transaction(DB db,const string& command){
    bool active=inTransaction(db);
    check(command=="BEGIN"?!active:active,active?"既に開始済みです":"未開始です");
    control(db,command);
    return hajimu_bool(true);
}

template<class DB,class Execute>
static Value batch(DB db,Args a,Execute execute){
    istringstream input(str(a[1]));
    string verb;
    input>>verb;
    for(char& c:verb) c=char(toupper((unsigned char)c));
    check(verb=="INSERT" || verb=="UPDATE" || verb=="DELETE",
          "一括実行はINSERT、UPDATE、DELETEに対応しています");
    int n=len(a[2]);
    check(n>0,"パラメータ行がありません");
    transaction(db,"BEGIN");
    int i=0;
    double affected=0;
    try {
        for(;i<n;i++) affected+=execute(at(a[2],i));
        transaction(db,"COMMIT");
    } catch(const exception& e){
        string reason=(i<n?to_string(i+1)+"行目: ":"確定時: ")+string(e.what());
        try {
            if(inTransaction(db)) control(db,"ROLLBACK");
        } catch(const exception& rollback){
            reason+=" / 取消失敗: "+string(rollback.what());
        }
        throw runtime_error(reason);
    }
    return hajimu_number(affected);
}

// 上限はDB側に渡す。ページ境界を固定するため呼び出し側で一意な順序を指定する。
static string querySql(int argc,Args a){
    string sql=str(a[1]);
    if(argc==3) return sql;
    int limit=integer(a[3],1,10000),offset=integer(a[4]);
    return "SELECT * FROM ("+selectOnly(a)+"\n) AS hj_page LIMIT "+to_string(limit)+" OFFSET "+to_string(offset);
}

#define DB_COMMAND(name,sql) static Value name(int,Args a){return transaction(dbs.get(a[0]).get(),sql);}
#define DB_TRANSACTIONS DB_COMMAND(beginTx,"BEGIN") DB_COMMAND(commitTx,"COMMIT") DB_COMMAND(rollbackTx,"ROLLBACK")
#define DB_API \
    API("CSV出力","export_csv",exportCsv,4), \
    API("開始","begin",beginTx,1),API("確定","commit",commitTx,1),API("取消","rollback",rollbackTx,1), \
    API("ページ取得","page",query<false>,5),API("詳細ページ","page_info",query<true>,5), \
    API("実行","query",query<false>,3),API("詳細実行","query_info",query<true>,3), \
    API("一括実行","execute_many",many,3),API("待機時間","timeout",timeoutMs,2),API("閉じる","close",closeDb,1)
