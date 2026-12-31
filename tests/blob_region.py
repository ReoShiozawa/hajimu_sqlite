"""実HajimuでBLOBの一部だけを操作し、別のsqlite3接続から永続状態を検証する。"""
import json
import sqlite3
import subprocess
import sys
import tempfile
from pathlib import Path

runtime=Path(sys.argv[1]).resolve()
plugin=Path(__file__).resolve().parents[1]/"hajimu_sqlite.hjp"
with tempfile.TemporaryDirectory() as tmp:
    root=Path(tmp); db=root/"sample.sqlite"
    with sqlite3.connect(db) as seed:
        seed.executescript('''PRAGMA journal_mode=WAL;
        CREATE TABLE parts("rowid" TEXT, "geo""bytes" BLOB, locked INTEGER DEFAULT 0);
        CREATE TABLE edits(id INTEGER);
        CREATE TRIGGER updated AFTER UPDATE ON parts BEGIN INSERT INTO edits VALUES(NEW._rowid_); END;
        CREATE TRIGGER denied BEFORE UPDATE ON parts WHEN OLD.locked=1 BEGIN SELECT RAISE(ABORT,'locked'); END;
        ''')
        seed.execute('INSERT INTO parts(_rowid_, "rowid","geo""bytes") VALUES(?,?,?)',(9223372036854775807,"not id",bytes(range(256))*400))
        seed.execute('INSERT INTO parts("geo""bytes", locked,_rowid_) VALUES(?,1,1)',(bytes([1,2,3]),))
        seed.execute('INSERT INTO parts("geo""bytes",_rowid_) VALUES(?,2)',("text",))
    field=json.dumps('geo"bytes')
    args=f'db_id,"parts",{field},"9223372036854775807"'
    def run(src):
        f=root/"blob.jp"
        f.write_text(f'取り込む "{plugin}" として DB\n'+src,encoding="utf8")
        p=subprocess.run([runtime,f],cwd=root,check=True,capture_output=True,text=True,timeout=30)
        assert not p.stderr,p.stderr
        return p.stdout.splitlines()
    lines=run(f'''var db_id = DB["open"]("sample.sqlite")
print(DB["BLOB領域読込"]({args},255,4))
print(DB["blob_read_range"]({args},102400,0))
print(DB["blob_read_range"]({args},102400,1))
print(DB["blob_read_range"]({args},0,16385))
print(DB["blob_patch_range"]({args},255,[7,0,255]))
print(DB["begin"](db_id))
print(DB["BLOB領域更新"]({args},255,[7,0,255]))
print(DB["blob_read_range"]({args},255,4))
print(DB["rollback"](db_id))
print(DB["blob_read_range"]({args},255,4))
print(DB["begin"](db_id))
print(DB["blob_patch_range"]({args},102397,[254,0,128]))
print(DB["commit"](db_id))
print(DB["blob_read_range"](db_id,"parts",{field},2,0,1))
print(DB["begin"](db_id))
print(DB["blob_patch_range"](db_id,"parts",{field},1,0,[9]))
print(DB["rollback"](db_id))
print(DB["close"](db_id))
var rd = DB["open_readonly"]("sample.sqlite")
print(DB["begin"](rd))
print(DB["blob_patch_range"](rd,"parts",{field},"9223372036854775807",0,[0]))
print(DB["rollback"](rd))
print(DB["close"](rd))''')
    assert lines==["[102400, [255, 0, 1, 2]]","[102400, []]","null","null","null","真","真",
                   "[102400, [7, 0, 255, 2]]","真","[102400, [255, 0, 1, 2]]","真","真","真",
                   "null","真","null","真","真","真","null","真","真"],lines
    with sqlite3.connect(db) as inspect:
        b,kind=inspect.execute('SELECT "geo""bytes",typeof("geo""bytes") FROM parts WHERE _rowid_=?',
                               (9223372036854775807,)).fetchone()
        assert kind=="blob" and b==(bytes(range(256))*400)[:-3]+bytes([254,0,128])
        assert inspect.execute("SELECT * FROM edits").fetchall()==[(9223372036854775807,)]
print("PASS BLOB range: WAL persistence, maximum rowid, size, byte limits, rollback, trigger, read-only and typed cell")
