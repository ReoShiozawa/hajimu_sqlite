# hajimu_sqlite の仕様と使用例

`エラー情報 / error_info()` はエラーがなければ `[]`、あれば
`["hajimu_sqlite", 種別, コード, 説明]` を返します。種別とコードはDBのエラー情報です。
通常のAPIを次に呼び出す前に取得してください。`last_error()` と同様、照会だけではエラーは消えません。

[READMEに戻る](../README.md)

- CSV出力/export_csv(db, sql, params, path) はSELECTの結果をUTF-8 CSVに逐次保存し、ヘッダーを除く行数を返す。NULLは引用符なしの空欄。SQLiteのBLOBはhex()で変換する。このパッケージで開いているDB（ATTACHしたDBを含む）とそのジャーナルは出力先にできない。それ以外の既存ファイルは置換するため、出力先は専用のCSVファイルにする。表計算ソフトで数式として解釈されうる入力は事前に処理する。
- v1.5.1の実行系では配列を何万回も返すループでメモリ使用量が増える場合がある。大量出力にはCSV出力を使い、集計にはSQL側のGROUP BY等を推奨。

- ページ取得/page(db, sql, params, 件数, オフセット) と 詳細ページ/page_info(...) は SELECT の取得範囲をDB側で制限する。件数は1〜10000、オフセットは0始まり。末尾にセミコロンを付けない。一意なORDER BYを指定すること。巨大な表では WHERE id > ? ORDER BY id とオフセット0で前回最後のIDから読み進める。複数ページで一貫した結果が必要なら適切な分離レベルのトランザクションを使用する。
- 通常のqueryは件数制限なし。pageも1行のサイズは制限しない。SQLはアプリケーションで管理し、外部の値は必ずパラメータに渡す。

- 開始/begin(db)、確定/commit(db)、取消/rollback(db) は成功時に真。二重開始・未開始での確定は失敗。PostgreSQLでSQLエラーが起きたら必ず取消してから再使用する。
- 詳細実行/query_info(db, sql, params) は [列名配列, 行配列, 更新件数]。SELECTの更新件数は0。重複した列名も順番を保持する。
- PostgreSQLの詳細実行はbool・int2/4/8・float4/8を基本型で返す。NUMERIC、日時、非有限値、絶対値が2の53乗以上の整数は文字列。通常の実行は従来どおり文字列とnull。
- 一括実行/execute_many(db, sql, 行配列) は1回準備した文を再利用。INSERT/UPDATE/DELETEのみ、RETURNINGなし。成功時は合計更新件数。途中失敗時は全件取消を試み、エラーに行番号を付ける。既存トランザクション内では拒否。通信切断で確定の成否が不明な場合、再送前にDBを確認する。
- 待機時間/timeout(db, ミリ秒) は0〜3600000。SQLiteはロック待機（初期3000、0で待機なし）、PostgreSQLはstatement_timeout（0で無制限）。接続時の上限は接続文字列で connect_timeout=5 のように秒単位で指定。
- バイナリはパラメータ1個を0〜255の整数配列にする。例：[[0,128,255]]。SQLiteはBLOBで保存し取得時は "0080ff"。PostgreSQLは $1::bytea として渡し、出力はサーバーのbytea_output設定に従う。桁数の多い数値や金額は文字列で渡す。
- SQLite専用：読取専用/open_readonly(path)、最終ID/last_id(db)、バックアップ/backup(db, 新規パス)。バックアップは明示トランザクション外で実行。mainのみ、同じフォルダでハードリンクが使える場合に限る。既存ファイルは上書きしない。

```jp
取り込む "hajimu_sqlite" として DB
変数 d = DB["開く"](":memory:")
DB["実行"](d, "CREATE TABLE sales (product TEXT, price INTEGER)", [])
表示(DB["一括実行"](d, "INSERT INTO sales VALUES (?, ?)", [["茶", 120], ["水", 90]]))
変数 集計結果 = DB["詳細実行"](d, "SELECT sum(price) AS total FROM sales", [])
表示(集計結果[1][0][0])
DB["閉じる"](d)
```

PostgreSQLでは接続先とプレースホルダーを変更する。認証情報はソースに書かずlibpqの設定を使う。

```jp
取り込む "hajimu_postgres" として DB
変数 d = DB["接続"]("dbname=postgres connect_timeout=5")
DB["開始"](d)
変数 行一覧 = DB["詳細実行"](d, "SELECT $1::integer + 1 AS result", [41])
表示(行一覧[1][0][0])
DB["取消"](d)
DB["閉じる"](d)
```

上記は正常系の最小例。実際のアプリでは各操作直後に DB["エラー"]() を確認し、エラー内容を保存してから取消・切断する。

## 逐次取得 / Streaming reads (v0.4.0)

`columns` は行を取得せずに列名を返します。重複も空結果の列名も保持します。
`cursor` は負のハンドルを返し、`cursor_columns` は行を消費しません。
どちらもページ取得と同じ単一 SELECT の制限に従います。SQL は信頼できるものだけを使ってください。

```jp
取り込む "hajimu_sqlite" として P
var d = P["open"](":memory:")
var sql = "SELECT CAST(? AS INTEGER) AS n UNION ALL SELECT 2 ORDER BY n"
print(P["列名"](d, sql, [1]))
var c = P["cursor"](d, sql, [1])
if is_null(c):
    throw P["last_error"]()
end
print(P["カーソル列名"](c))
var rows = P["fetch"](c, 100)
while is_null(rows) == 偽:
    if len(rows) == 0:
        break
    end
    print(rows)
    rows = P["行取得"](c, 100)
end
if is_null(rows):
    throw P["エラー"]()
end
if is_null(P["close_cursor"](c)):
    throw P["last_error"]()
end
P["閉じる"](d)
```

`fetch` は1〜10000行ずつ、詳細実行と同じ型の二次元配列を返します。終端は空配列。
終端でも明示的に閉じてください。件数不正なら再試行可能、読取中の失敗時は自動解放。
接続ごとに1つだけで、開いている間は他の操作を拒否します。接続を閉じるとカーソルも無効になります。

Use a single trusted SELECT and bound values. `columns` describes it without fetching rows.
`fetch` returns up to 1–10000 typed rows per call, [] at EOF, null on failure.
Close even at EOF before reusing the connection. Invalid counts are retryable;
a read error or closing the connection invalidates the cursor. Row size is not bounded.

## エラーと取引 / Errors and transactions

`last_error`・`error_kind`・`error_code` は順不同で確認でき、次の通常操作で消えます。
種別は argument（入力等）、handle、busy、transaction、constraint、permission、sql、
io、cancelled など。コードは SQLite拡張コードの10進文字列（例：1555）。成功時・コードなしは空文字列。
`in_transaction` が真のときだけ保存点を操作できます。名前は空でなく、二重引用符を含まない63バイト以内。
保存点に戻した後も保存点は残ります。解放しても外側の取引は確定しません。
一括実行は従来どおり既存の取引内では使えません。

Read all diagnostics before any other operation, including rollback.
`error_code` returns the extended SQLite code as decimal text or an empty string. For partial recovery use
`begin` → `savepoint` → work → `rollback_to` on failure → `release_savepoint` → `commit`.
If recovery fails, roll back the whole transaction. Names must be 1–63 bytes without double quotes.

## 版管理と中断 / Versioned migrations and deadlines

```jp
取り込む "hajimu_sqlite" として P
var db = P["open"](":memory:")
P["実行時間制限"](db, 5000)
print(P["移行版"](db))
print(P["移行"](db, 1, ["CREATE TABLE books(id INTEGER PRIMARY KEY)"]))
print(P["migrate"](db, 2, ["ALTER TABLE books ADD COLUMN title TEXT"]))
P["close"](db)
```

- 未適用は0。1から連番で、1回につき1版分のSQL文字列配列を渡します。各要素は1文、パラメータ・結果列なし。成功時は現在版を返します。既存版を同一内容で再実行しても再適用しません。空白を含む内容の変更・欠番は `migration` エラー。過去版の指定はダウングレードではありません。
- 取引外で実行します。`BEGIN IMMEDIATE` 後に版を照合し、履歴と変更を一緒に確定します。失敗は null で、その版を取り消します。SQLに取引制御、PRAGMA、ATTACH/DETACH、一時表作成、履歴表操作は含めないでください。
- `main._hajimu_migrations` に version、script（各SQLをUTF-8バイト数とコロンで区切って連結）、applied_at（UTC）を保存します。user_version は変更しません。アプリ管理の信頼できるSQL専用です。秘密情報を埋め込まないでください。
- `query_timeout(db, ms)` は接続ごとに0〜3600000ミリ秒（初期0＝無制限）。query系、ページ、CSV、一括実行、移行、カーソルの各fetchが対象。SQLiteの進捗コールバックで約500命令ごとに経過時間を確認します。中断は `cancelled` / `"9"`。書込中断後は `in_transaction` を再確認してください。ロック待ちには別途 `timeout` を設定します。バックアップやOSの入出力を強制終了するものではありません。

Start at version 1 and pass one array of trusted, non-returning SQL statements per version.
Each version commits atomically with its history. Replaying identical SQL returns the current
version; edits and gaps fail. This is forward-only. Check for null before applying the next version.
The query deadline is cooperative, per operation (per fetch for cursors), not a hard wall-clock
limit. Zero disables it. The lock wait timeout is independent.

### BLOBを範囲指定で扱う

ファイルや形状のバイト列の一部だけが必要なとき、全体を16進文字列に変換せずに読めます。

| 日本語 / English | 引数 | 戻り値 |
|---|---|---|
| BLOB領域読込 / blob_read_range | db, テーブル名, 列名, rowid, 開始位置, 長さ | [BLOB全体のバイト数, バイト配列] |
| BLOB領域更新 / blob_patch_range | db, テーブル名, 列名, rowid, 開始位置, バイト配列 | 真。成功後にcommitが必要 |

開始位置は0始まり。読込は0〜16384バイト、更新は1〜16384バイトです。範囲外は切り詰めずエラーになります。空の読込で全体長だけを調べられます。符号付き64ビットのrowidは10進文字列でも指定でき、数値では正確に表せない値（例："9223372036854775807"）にも対応します。対象はmainデータベースのrowidを持つ通常テーブルで、実際にBLOB型が入っている列です。

```hajimu
取り込む "hajimu_sqlite" として DB
var db_id = DB["開く"]("parts.sqlite")
DB["実行"](db_id,"CREATE TABLE IF NOT EXISTS parts(id INTEGER PRIMARY KEY,payload BLOB)",[])
DB["実行"](db_id,"INSERT OR IGNORE INTO parts VALUES(1,zeroblob(8))",[])
DB["開始"](db_id)
var patch_ok = DB["BLOB領域更新"](db_id,"parts","payload",1,2,[0,128,255])
if patch_ok == null:
    表示(DB["エラー"]())
    DB["rollback"](db_id)
else:
    DB["commit"](db_id)
end
表示(DB["BLOB領域読込"](db_id,"parts","payload",1,2,3))
DB["close"](db_id)
```

更新は呼び出し側のトランザクション内でのみ実行し、長さを変えません。CHECK制約やUPDATEトリガーを迂回しないよう通常のUPDATEで対象セルを組み直すため、**更新対象のセル全体は16 MiB以下**です。読込はSQLiteの増分BLOB APIを使用し、同じ制限はありません。複数の読込を同じ時点の値に固定したいときもbegin/commitで囲んでください。競合の解消、リビジョンの比較、再試行は自動化しません。SQLite 3.26以降が必要です。

### 複数の領域を同じ時点で読む

`読取時点を固定 / begin_read_snapshot(db)` は `main` の読取時点を**呼び出し時に**固定します。その後に読む履歴、文書の行、`blob_read_range` の各領域は同じ状態です。最後は `commit`、失敗したら `rollback` してください。既に取引中なら失敗し、その取引は維持します。読み取り専用を強制するには、接続自体を `open_readonly` で作ってください。これはバックアップ作成ではありません。長時間維持すると WAL の回収を妨げるため、必要な部分を読んだら解放してください。配列として一度に受け取れるのは 16 KiB までです。
