// BEGIN DEFERRED だけでは、最初に読む瞬間まで WAL の世代は決まらない。
// 複数のBLOB領域と文書メタデータを同じ時点から読むため、ここで main を一度読む。
#pragma once
static Value beginReadSnapshot(int, Args a) {
    auto *db = ready(a[0]);
    check(!inTransaction(db), "実行中の取引を変更できません");
    control(db, "BEGIN DEFERRED");
    try {
        Deadline timer(dbs.get(a[0]));
        auto proof = prepare(db, "SELECT rootpage FROM main.sqlite_schema LIMIT 1");
        int rc = sqlite3_step(proof.get());
        if (rc != SQLITE_ROW && rc != SQLITE_DONE) sqliteFailure(db);
        return hajimu_bool(true);
    } catch (...) {
        // 自分で開始した取引だけを戻す。既存の取引は入口で拒否する。
        if (inTransaction(db)) control(db, "ROLLBACK");
        throw;
    }
}
