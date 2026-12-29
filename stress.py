"""実際のはじむプロセスで分割取得・画像変換を連続検証する。"""
import os
import pathlib
import subprocess
import sys
import tempfile
import time

package = sys.argv[1]
exe = pathlib.Path(sys.argv[2]).resolve()
plugin = pathlib.Path(f"hajimu_{package}.hjp").resolve()
rounds = int(os.environ.get("ROUNDS", "1"))
assert rounds > 0
if package == "image":
    code = f"""
var src = P["create"](4096, 3072, "red")
var count = 0
while count < {rounds}:
    var dst = P["clone"](src)
    print(P["fit"](dst, 320, 240))
    print(P["save_quality"](dst, "thumb.webp", 85))
    var photo = P["load"]("thumb.webp")
    var dims = P["size"](photo)
    print(dims[0] + dims[1])
    P["close"](photo)
    P["close"](dst)
    count += 1
end
print(P["close"](src))
"""
    expected = ["真", "真", "560"] * rounds + ["真"]
else:
    pg = package=="postgres"
    connect = 'connect' if pg else 'open'
    uri = "connect_timeout=5" if pg else "test.db"
    fill = ("INSERT INTO t SELECT generate_series(1,100000)" if pg else
            "WITH RECURSIVE seq(n) AS (VALUES(1) UNION ALL SELECT n+1 FROM seq WHERE n<100000) INSERT INTO t SELECT n FROM seq")
    bind = "$1" if pg else "?"
    code = f"""
var d = P["{connect}"]("{uri}")
P["query"](d, "CREATE TEMP TABLE t (id integer primary key)", [])
P["query"](d, "{fill}", [])
print(P["CSV出力"](d, "SELECT id FROM t ORDER BY id", [], "rows.csv"))
var pos = 0
var count = 0
while count < {rounds*100}:
    var info = P["page_info"](d, "SELECT id FROM t WHERE id > {bind} ORDER BY id", [pos], 1000, 0)
    print(info[1][0][0])
    print(info[1][999][0])
    pos += 1000
    if pos == 100000:
        pos = 0
    end
    count += 1
end
var streamRows = P["cursor"](d, "SELECT id FROM t ORDER BY id", [])
var streamCount = 0
while streamCount < 100:
    var chunk = P["fetch"](streamRows, 1000)
    print(chunk[0][0])
    print(chunk[999][0])
    streamCount += 1
end
print(len(P["fetch"](streamRows, 1000)))
print(P["close_cursor"](streamRows))
var tailRows = P["page"](d, "SELECT id FROM t ORDER BY id", [], 1, 99999)
print(tailRows[0][0])
P["page"](d, "SELECT id FROM t", [], 10001, 0)
print(P["last_error"]() != "")
print(P["close"](d))
"""
    expected = ["100000"] + [str(i+j) for i in range(0,100000,1000) for j in (1,1000)] * (rounds + 1) + ["0","真","100000","真","真"]

if package=="sqlite":
    code += """
var src = P["open"]("test.db")
P["query"](src, "CREATE TABLE marker (value TEXT)", [])
P["query"](src, "INSERT INTO marker VALUES (?)", ["保存"])
var another = P["open"]("other.db")
P["query"](src, "ATTACH DATABASE ? AS extra", ["attached.db"])
P["export_csv"](src, "SELECT 1", [], "./test.db")
print(P["last_error"]() != "")
P["export_csv"](src, "SELECT 1", [], "test.db-wal")
print(P["last_error"]() != "")
P["export_csv"](src, "SELECT 1", [], "other.db")
print(P["last_error"]() != "")
P["export_csv"](src, "SELECT 1", [], "attached.db")
print(P["last_error"]() != "")
P["close"](another)
print(P["backup"](src, "copy.db"))
print(P["close"](src))
"""
    expected += ["真"]*6

# 返却値を変数に保持したまま別の呼び出しを行い、解放後も内容が壊れないかを検査する。
if package=="image":
    code += """
var pic = P["create"](16, 16, "red")
var idx = 0
while idx < 500:
    var channels = P["pixel"](pic, 1, 1)
    P["pixel"](pic, 20, 0)
    var message = P["last_error"]()
    P["size"](pic)
    print(message != "")
    print(channels[0])
    idx += 1
end
P["close"](pic)
"""
    expected += ["真","255"]*500
else:
    code += f"""
var conn = P["{connect}"]("{uri}")
var idx = 0
while idx < 500:
    var table_result = P["query_info"](conn, "SELECT CAST({bind} AS TEXT) AS col1, NULL AS col2", ["日本語"])
    P["query"](conn, "SELECT * FROM hj_missing_table", [])
    var message = P["last_error"]()
    P["query"](conn, "SELECT 1", [])
    print(message != "")
    print(table_result[0][0])
    print(table_result[1][0][0])
    idx += 1
end
P["close"](conn)
"""
    expected += ["真","col1","日本語"]*500

with tempfile.TemporaryDirectory() as tmp:
    path=pathlib.Path(tmp)/"load.jp"
    path.write_text(f'取り込む "{plugin.as_posix()}" として P\n'+code,encoding="utf-8")
    start=time.monotonic()
    result=subprocess.run([exe,path],cwd=tmp,capture_output=True,encoding="utf-8",timeout=900)
    if result.returncode or result.stdout.splitlines()!=expected:
        raise RuntimeError((result.returncode,result.stdout[:300],result.stderr[:800]))
    if package != "image":
        import csv
        with (pathlib.Path(tmp)/"rows.csv").open(newline="") as fh:
            rows=csv.reader(fh)
            assert next(rows)==["id"]
            assert all(next(rows)==[str(i)] for i in range(1,100001))
            assert next(rows,None) is None
    print(package,rounds,"rounds",round(time.monotonic()-start,2),"sec")
