#pragma once
extern "C" {
#include "hajimu_plugin.h"
HAJIMU_PLUGIN_ABI_EXPORT()
}
#include <cmath>
#include <memory>
#include <string>
#include <vector>
#include <map>
#include <stdexcept>
#include <sstream>
#include <iomanip>
#include <fstream>
#include <algorithm>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

using namespace std;
using Args = const Value*;
static thread_local string errorText;
static thread_local string errorKind,errorCode;
[[noreturn]] static void fail(string kind,string message,string code=""){
    errorKind=std::move(kind);
    errorCode=std::move(code);
    throw runtime_error(message);
}
static void check(bool ok, string message) {
    if (!ok) throw runtime_error(message);
}
// Windows公式版(v1.5.2)はMSVCRT、プラグインはUCRT64。
// 本体に所有権を渡す文字列・配列だけを本体と同じヒープで確保する。
#if defined(_WIN32) && !defined(HAJIMU_HOST_UCRT)
template<class T> static T hostFunction(const char* name){
    auto module=GetModuleHandleW(L"msvcrt.dll");
    auto fn=module?GetProcAddress(module,name):nullptr;
    if(!fn) throw runtime_error("MSVCRTが必要です");
    return reinterpret_cast<T>(fn);
}
static void* hostAllocate(size_t n){
    static auto allocate=hostFunction<void*(__cdecl*)(size_t)>("malloc");
    auto p=allocate(n);
    if(!p) throw bad_alloc();
    return p;
}
[[maybe_unused]] static void hostFree(void* p){
    static auto release=hostFunction<void(__cdecl*)(void*)>("free");
    release(p);
}
[[maybe_unused]] static Value hostArray(){
    Value v{};
    v.type=VALUE_ARRAY;
    v.array.capacity=4;
    v.array.elements=static_cast<Value*>(hostAllocate(4*sizeof(Value)));
    return v;
}
[[maybe_unused]] static void hostPush(Value* array,Value item){
    auto& data=array->array;
    if(data.length>=data.capacity){
        check(data.capacity<=INT32_MAX/2,"配列の容量上限です");
        auto next=static_cast<Value*>(hostAllocate(2*size_t(data.capacity)*sizeof(Value)));
        memcpy(next,data.elements,data.length*sizeof(Value));
        hostFree(data.elements);
        data.elements=next;
        data.capacity*=2;
    }
    data.elements[data.length++]=item;
}
#define hajimu_array hostArray
#define hajimu_array_push hostPush
#else
[[maybe_unused]] static void hostFree(void* p){free(p);}
#endif
[[maybe_unused]] static string str(const Value& v) {
    check(v.type == VALUE_STRING && v.string.data, "文字列が必要です");
    check(strlen(v.string.data)==size_t(v.string.byte_length),"NULは使えません");
    return v.string.data;
}
[[maybe_unused]] static double num(const Value& v) {
    check(v.type == VALUE_NUMBER && isfinite(v.number), "有限の数値が必要です");
    return v.number;
}
[[maybe_unused]] static int integer(const Value& v,int low=0,int high=2147483647) {
    double x=num(v);
    check(x>=low && x<=high && trunc(x)==x, "整数の範囲外です");
    return int(x);
}
[[maybe_unused]] static int len(const Value& v) {
    check(v.type==VALUE_ARRAY,"配列が必要です");
    return v.array.length;
}
[[maybe_unused]] static const Value& at(const Value& v,int i) {
    check(i>=0 && i<len(v),"配列の範囲外です");
    return v.array.elements[i];
}
[[maybe_unused]] static string scalar(const Value& v) {
    if(v.type==VALUE_NULL) return "";
    if(v.type==VALUE_BOOL) return v.boolean?"true":"false";
    if(v.type==VALUE_STRING) return str(v);
    ostringstream out;
    out<<setprecision(17)<<num(v);
    return out.str();
}
[[maybe_unused]] static Value textValue(const string& s) {
    check(s.find('\0')==string::npos,"バイナリは非対応です");
#if defined(_WIN32) && !defined(HAJIMU_HOST_UCRT)
    Value v{};
    v.type=VALUE_STRING;
    v.string.data=static_cast<char*>(hostAllocate(s.size()+1));
    memcpy(v.string.data,s.c_str(),s.size()+1);
    v.string.byte_length=int(s.size());
    v.string.capacity=int(s.size()+1);
#else
    Value v=hajimu_string(s.c_str());
#endif
    v.string.char_length=count_if(s.begin(),s.end(),[](unsigned char c){return (c&192)!=128;});
    return v;
}
template<class T> struct Handles {
    map<int,T> objects;
    int next=0;
    Value add(T obj){
        check(next<2147483647,"ハンドル上限");
        objects.emplace(++next,std::move(obj));
        return hajimu_number(next);
    }
    T& get(const Value& v){
        auto it=objects.find(integer(v));
        if(it==objects.end()) fail("handle","無効なハンドルです");
        return it->second;
    }
    Value close(const Value& v){
        if(!objects.erase(integer(v))) fail("handle","無効なハンドルです");
        return hajimu_bool(true);
    }
};
static Value lastError(int,Value*) {return textValue(errorText);}
// 情報を読むだけで直前のエラーを消さないよう、safe を経由せず登録する。
static Value errorInfo(int,Value*){
    auto result=hajimu_array();
    if(errorText.empty()) return result;
    hajimu_array_push(&result,textValue("hajimu_sqlite"));
    hajimu_array_push(&result,textValue(errorKind.empty()?"operation":errorKind));
    hajimu_array_push(&result,textValue(errorCode));
    hajimu_array_push(&result,textValue(errorText));
    return result;
}
static Value lastKind(int,Value*) {return textValue(errorKind);}
static Value lastCode(int,Value*) {return textValue(errorCode);}
template<Value(*fn)(int,Args)> static Value safe(int n,Value* a){
    errorText.clear();
    errorKind.clear();
    errorCode.clear();
    try {return fn(n,a);}
    catch(const exception& e){errorText=e.what();}
    catch(...){errorText="処理失敗";}
    if(errorKind.empty()) errorKind="argument";
    return hajimu_null();
}
#define API(j,e,f,n) {j,safe<f>,n,n},{e,safe<f>,n,n}
#ifndef PACKAGE_VERSION
#define PACKAGE_VERSION "0.1.0"
#endif
#define PLUGIN(name,...) \
extern "C" HAJIMU_PLUGIN_EXPORT HajimuPluginInfo* hajimu_plugin_init(){ \
    static HajimuPluginFunc funcs[]={__VA_ARGS__,{"エラー情報",errorInfo,0,0},{"error_info",errorInfo,0,0}, \
        {"エラー",lastError,0,0},{"last_error",lastError,0,0}, \
        {"エラー種別",lastKind,0,0},{"error_kind",lastKind,0,0}, \
        {"エラーコード",lastCode,0,0},{"error_code",lastCode,0,0}}; \
    static HajimuPluginInfo info={name,PACKAGE_VERSION,"HajimuProject",name,funcs,int(sizeof(funcs)/sizeof(*funcs))}; \
    return &info; \
} \
extern "C" HAJIMU_PLUGIN_EXPORT bool hajimu_plugin_borrows_arguments(BuiltinFn fn){ \
    auto info=hajimu_plugin_init(); \
    for(int i=0;i<info->function_count;i++) if(info->functions[i].fn==fn) return true; \
    return false; \
}
