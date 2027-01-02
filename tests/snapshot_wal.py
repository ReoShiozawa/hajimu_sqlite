"""実ランタイムの二接続とプロセス途中終了を、使い捨てWAL DBのみで確認する。"""
import json
import os
from pathlib import Path
import sqlite3
import subprocess
import sys
import tempfile

runtime = Path(sys.argv[1]).resolve(strict=True)
plugin = Path(__file__).resolve().parents[1] / "hajimu_sqlite.hjp"
imports = '取り込む ' + json.dumps(str(plugin), ensure_ascii=False) + ' として DB\n'
with tempfile.TemporaryDirectory() as td:
    root = Path(td)
    filename = root / 'doc.sqlite'
    size = 20 * 1024 * 1024 + 3
    with sqlite3.connect(filename) as db:
        db.execute('PRAGMA journal_mode=WAL')
        db.execute('CREATE TABLE pages(data BLOB)')
        db.execute('INSERT INTO pages(data) VALUES(zeroblob(?))', (size,))
        db.execute('CREATE TABLE m(version INTEGER)')
        db.execute('INSERT INTO m VALUES (1)')
    # Use two actual plugin connections. Reading after commit cannot accidentally pin
    # the new version, even though the consumer had not read the application tables yet.
    program = root/'snap.jp'
    program.write_text(imports + f"""
var r=DB["open_readonly"]("doc.sqlite")
var w=DB["open"]("doc.sqlite")
print(DB["begin_read_snapshot"](r))
print(DB["begin_read_snapshot"](r))
print(DB["begin"](w))
print(DB["query"](w,"UPDATE m SET version=2",[])!=null)
print(DB["query"](w,"INSERT INTO pages(rowid,data) VALUES(2,X'00ff')",[])!=null)
print(DB["commit"](w))
print(DB["query"](r,"SELECT version FROM m",[]))
print(DB["blob_read_range"](r,"pages","data",2,0,2))
print(DB["blob_read_range"](r,"pages","data",1,{size-3},3))
print(DB["commit"](r))
print(DB["query"](r,"SELECT version FROM m",[]))
print(DB["blob_read_range"](r,"pages","data",2,0,2))
print(DB["close"](r))
print(DB["close"](w))
""", encoding='utf8')
    out = subprocess.run([runtime,program], cwd=root, text=True, encoding='utf8', capture_output=True)
    assert out.returncode == 0, (out.stdout,out.stderr)
    assert out.stdout.splitlines() == ['真','null','真','真','真','真','[[1]]','null',f'[{size}, [0, 0, 0]]','真','[[2]]','[2, [0, 255]]','真','真'], (out.stdout,out.stderr)
    # Explicit synchronisation instead of a fixed sleep; kill only our own child,
    # while two related writes are uncommitted, then reopen from an independent DB.
    crash = root/'writer.jp'
    crash.write_text(imports + """
var w=DB["open"]("doc.sqlite")
if not DB["begin"](w) then
    throw "begin"
end
if DB["query"](w,"UPDATE m SET version=99",[])==null then
    throw "update"
end
if not DB["blob_patch_range"](w,"pages","data",2,0,[77]) then
    throw "patch"
end
write_file("staged","ready")
while true:
    sleep(5)
end
""", encoding='utf8')
    import time
    with subprocess.Popen([runtime,crash], cwd=root, stdout=subprocess.PIPE,stderr=subprocess.PIPE) as worker:
        try:
            deadline=time.monotonic()+12
            while not (root/'staged').exists():
                if worker.poll() is not None: raise RuntimeError(worker.communicate())
                if time.monotonic()>=deadline: raise TimeoutError('writer did not reach staged writes')
                time.sleep(.02)
        finally:
            if worker.poll() is None: worker.kill()
            worker.wait(timeout=5)
    with sqlite3.connect(filename) as db:
        assert db.execute('PRAGMA integrity_check').fetchone()==('ok',)
        assert db.execute('SELECT version FROM m').fetchone()==(2,)
        assert db.execute('SELECT hex(data) FROM pages WHERE rowid=2').fetchone()==('00FF',)
print('PASS real WAL snapshot, 20MiB bounded tail, rollback after writer termination; no power-loss durability claim')
