// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#include <pthread.h>
#include <sqlite3.h>

#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace {

struct connection {
    sqlite3* database;
    sqlite3_mutex* mutex;
    pthread_t owner;
};

bool execute(sqlite3* database, const char* sql)
{
    if (sqlite3_exec(database, sql, nullptr, nullptr, nullptr) == SQLITE_OK)
        return true;
    std::fprintf(stderr, "SQLite statement failed %s\n", sqlite3_errmsg(database));
    return false;
}

bool check_rows(sqlite3* database, int rows, int sum)
{
    sqlite3_stmt* statement = nullptr;
    if (sqlite3_prepare_v2(database, "SELECT count(*), sum(value) FROM entries", -1, &statement, nullptr)
        != SQLITE_OK)
        return false;
    const bool matches = sqlite3_step(statement) == SQLITE_ROW
        && sqlite3_column_int(statement, 0) == rows && sqlite3_column_int(statement, 1) == sum
        && sqlite3_step(statement) == SQLITE_DONE;
    return sqlite3_finalize(statement) == SQLITE_OK && matches;
}

void* try_locked_connection(void* argument)
{
    auto& state = *static_cast<connection*>(argument);
    if (pthread_equal(state.owner, pthread_self()))
        return nullptr;
    const int result = sqlite3_mutex_try(state.mutex);
    if (result == SQLITE_OK)
        sqlite3_mutex_leave(state.mutex);
    return result == SQLITE_BUSY ? argument : nullptr;
}

void* transact(void* argument)
{
    auto& state = *static_cast<connection*>(argument);
    if (pthread_equal(state.owner, pthread_self()) || sqlite3_mutex_try(state.mutex) != SQLITE_OK)
        return nullptr;
    sqlite3_mutex_leave(state.mutex);
    auto* database = state.database;
    if (!execute(database, "BEGIN IMMEDIATE; INSERT INTO entries VALUES (12); COMMIT;")
        || !sqlite3_get_autocommit(database) || !check_rows(database, 2, 42)
        || !execute(database, "BEGIN; UPDATE entries SET value = value + 1;")
        || sqlite3_get_autocommit(database) || !check_rows(database, 2, 44)
        || !execute(database, "ROLLBACK;") || !sqlite3_get_autocommit(database))
        return nullptr;
    return argument;
}

bool run_thread(connection& state, void* (*entry)(void*))
{
    pthread_t worker;
    if (pthread_create(&worker, nullptr, entry, &state))
        return false;
    void* completed = nullptr;
    if (pthread_join(worker, &completed))
        std::_Exit(7);
    return completed == &state;
}

}

int main()
{
    if (sqlite3_libversion_number() != SQLITE_VERSION_NUMBER || std::strcmp(sqlite3_sourceid(), SQLITE_SOURCE_ID)
        || sqlite3_threadsafe() != 1 || !sqlite3_compileoption_used("MUTEX_PTHREADS")
        || sqlite3_config(SQLITE_CONFIG_SERIALIZED) != SQLITE_OK || sqlite3_initialize() != SQLITE_OK)
        return 1;
    sqlite3* database = nullptr;
    constexpr int flags = SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE | SQLITE_OPEN_MEMORY | SQLITE_OPEN_FULLMUTEX;
    if (sqlite3_open_v2(":memory:", &database, flags, nullptr) != SQLITE_OK)
        return 2;
    connection state { database, sqlite3_db_mutex(database), pthread_self() };
    int result = 0;
    if (!state.mutex || !execute(database, "CREATE TABLE entries(value INTEGER NOT NULL); INSERT INTO entries VALUES (30);"))
        result = 3;
    else {
        sqlite3_mutex_enter(state.mutex);
        // The worker only tries the held mutex, so joining here never waits on its release.
        const bool busy = run_thread(state, try_locked_connection);
        sqlite3_mutex_leave(state.mutex);
        if (!busy)
            result = 4;
        else if (!run_thread(state, transact) || !check_rows(database, 2, 42))
            result = 5;
    }
    if (sqlite3_close(database) != SQLITE_OK || sqlite3_shutdown() != SQLITE_OK)
        return 6;
    if (result)
        return result;
    std::printf("WEBKIT_SQLITE_MEMORY_PASS version=%s threadsafe=1 mutex=busy commit=42 rollback=42 rows=2\n",
                SQLITE_VERSION);
    return 0;
}
