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
static void check(bool ok, string message) {
    if (!ok) throw runtime_error(message);
}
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
    Value v=hajimu_string(s.c_str());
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
        check(it!=objects.end(),"無効なハンドルです");
        return it->second;
    }
    Value close(const Value& v){
        check(objects.erase(integer(v))==1,"無効なハンドルです");
        return hajimu_bool(true);
    }
};
static Value lastError(int,Value*) {return textValue(errorText);}
template<Value(*fn)(int,Args)> static Value safe(int n,Value* a){
    errorText.clear();
    try {return fn(n,a);}
    catch(const exception& e){errorText=e.what();}
    catch(...){errorText="処理失敗";}
    return hajimu_null();
}
#define API(j,e,f,n) {j,safe<f>,n,n},{e,safe<f>,n,n}
#ifndef PACKAGE_VERSION
#define PACKAGE_VERSION "0.1.0"
#endif
#define PLUGIN(name,...) \
extern "C" HAJIMU_PLUGIN_EXPORT bool hajimu_plugin_borrows_arguments(BuiltinFn){return true;} \
extern "C" HAJIMU_PLUGIN_EXPORT HajimuPluginInfo* hajimu_plugin_init(){ \
    static HajimuPluginFunc funcs[]={__VA_ARGS__,{"エラー",lastError,0,0},{"last_error",lastError,0,0}}; \
    static HajimuPluginInfo info={name,PACKAGE_VERSION,"HajimuProject",name,funcs,int(sizeof(funcs)/sizeof(*funcs))}; \
    return &info; \
}
