# hajimu_sqlite 0.3.1

SQLiteの接続・SQL実行

Build: `make` (C++17). Linux: `libsqlite3-dev`. Windows: MSYS2 UCRT64 `mingw-w64-ucrt-x86_64-sqlite3`.

macOS: macOS SQLite3。依存ライブラリは実行時も必要です。

失敗時は直後に エラー/last_error() で確認。単一スレッド向け。

| 名前 | 基本API | 制約 |
|---|---|---|
| sqlite | 開く/open(path)、実行/query(db,sql,引数配列)、閉じる/close(db) | SQLite3。? で値を指定。1文ずつ。BLOBは小文字の16進表記で取得。大きな整数は文字列 |

## API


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
取り込む "./hajimu_sqlite.hjp" として DB
変数 d = DB["開く"](":memory:")
DB["実行"](d, "CREATE TABLE sales (product TEXT, price INTEGER)", [])
表示(DB["一括実行"](d, "INSERT INTO sales VALUES (?, ?)", [["茶", 120], ["水", 90]]))
変数 集計結果 = DB["詳細実行"](d, "SELECT sum(price) AS total FROM sales", [])
表示(集計結果[1][0][0])
DB["閉じる"](d)
```

PostgreSQLでは接続先とプレースホルダーを変更する。認証情報はソースに書かずlibpqの設定を使う。

```jp
取り込む "./hajimu_postgres.hjp" として DB
変数 d = DB["接続"]("dbname=postgres connect_timeout=5")
DB["開始"](d)
変数 行一覧 = DB["詳細実行"](d, "SELECT $1::integer + 1 AS result", [41])
表示(行一覧[1][0][0])
DB["取消"](d)
DB["閉じる"](d)
```

上記は正常系の最小例。実際のアプリでは各操作直後に DB["エラー"]() を確認し、エラー内容を保存してから取消・切断する。

