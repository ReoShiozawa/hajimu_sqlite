# hajimu_sqlite

SQLite for Hajimu · [v0.4.0](https://github.com/ReoShiozawa/hajimu_sqlite/releases/tag/v0.4.0) · [API](#api) · [技術資料](docs/usage.md) · [変更履歴](CHANGELOG.md)

ファイルひとつでデータを保存できます。まずはメモリ上のデータベースで、値をSQLに直接埋め込まずに問い合わせてみます。

## 導入

[はじむ](https://github.com/ReoShiozawa/hajimu) v1.5.2 と最新の署名付き公式レジストリで確認しています。対象は macOS arm64、Ubuntu 24.04 x64、Windows x64 です。

```sh
# 新しいディレクトリでのみ初期化
hajimu pkg init
hajimu pkg add hajimu_sqlite
hajimu pkg audit
```

既存プロジェクトは初期化せず、更新時は `hajimu pkg update hajimu_sqlite` を実行します。名前が見つからない場合は[公式一覧の更新と実行環境の準備](https://github.com/ReoShiozawa/hajimu/blob/main/docs/PACKAGE_MANAGEMENT_V2.md)を確認してください。

| macOS | Ubuntu 24.04 | Windows・MSYS2 UCRT64 |
|---|---|---|
| SQLite 3（macOS標準） | `apt install libsqlite3-dev` | `pacman -S --needed mingw-w64-ucrt-x86_64-sqlite3` |

ソースビルド用の開発ファイルも含みます。WindowsではUCRT64のbinをPATHに含めてください。

## 最初のプログラム

書き込みをまとめるときは begin → commit、失敗時は rollback を使います。バックアップには既存ファイルでないパスが必要です。

[examples/quickstart.jp](examples/quickstart.jp) をプロジェクト直下で `hajimu quickstart.jp` として実行します。

```jp
取り込む "hajimu_sqlite" として P
変数 db = P["開く"](":memory:")
変数 rows = P["実行"](db, "SELECT ? + ?", [20, 22])
表示(rows[0][0])
P["閉じる"](db)
```

出力例：

```text
42
```

## API

日本語名と英語名は同じ関数です。引数の順序も共通です。

| 日本語 | 英語と引数 |
|---|---|
| `バックアップ` | `backup(db, path)` |
| `開く` | `open(path)` |
| `読取専用` | `open_readonly(path)` |
| `最終ID` | `last_id(db)` |
| `CSV出力` | `export_csv(db, sql, params, path)` |
| `開始` | `begin(db)` |
| `確定` | `commit(db)` |
| `取消` | `rollback(db)` |
| `ページ取得` | `page(db, sql, params, limit, offset)` |
| `詳細ページ` | `page_info(db, sql, params, limit, offset)` |
| `実行` | `query(db, sql, params)` |
| `詳細実行` | `query_info(db, sql, params)` |
| `一括実行` | `execute_many(db, sql, rows)` |
| `待機時間` | `timeout(db, ms)` |
| `閉じる` | `close(db)` |
| `移行版` | `migration_version(db)` |
| `移行` | `migrate(db, version, statements)` |
| `実行時間制限` | `query_timeout(db, ms)` |
| `列名` | `columns(db, sql, params)` |
| `カーソル` | `cursor(db, sql, params)` |
| `カーソル列名` | `cursor_columns(cursor)` |
| `行取得` | `fetch(cursor, count)` |
| `カーソルを閉じる` | `close_cursor(cursor)` |
| `取引中` | `in_transaction(db)` |
| `保存点` | `savepoint(db, name)` |
| `保存点に戻す` | `rollback_to(db, name)` |
| `保存点解放` | `release_savepoint(db, name)` |
| `エラー種別` | `error_kind()` |
| `エラーコード` | `error_code()` |
| `エラー` | `last_error()` |

失敗時は次の操作の前に `P["エラー"]()` を確認してください。通常の戻り値が偽、空配列、0の場合と区別できます。制限とデータ形式は[技術資料](docs/usage.md)を参照してください。

追加 API（未公開）はソースビルド用です。 [Migrations and deadlines / 版管理と実行時間制限](docs/usage.md)

## 開発とテスト

C++17、make、Python 3を使います。リポジトリ直下で実行してください。

```sh
make test HAJIMU=/path/to/nihongo
```

修正PRには、変更前に失敗して変更後に成功する最小の例を添えてください。[不具合報告](https://github.com/ReoShiozawa/hajimu_sqlite/issues/new)にはOS、はじむとパッケージの版、期待結果、実際の出力を記載し、認証情報や個人データは除いてください。

## ライセンス
[MIT License](LICENSE) © 2026 Reo Shiozawa。
[第三者の権利表示と再配布条件](THIRD_PARTY_NOTICES.txt)も参照してください。


[BLOBの領域読込・トランザクション内更新](docs/usage.md#blobを範囲指定で扱う)は、バイナリを小さなバイト配列として受け渡せます。
