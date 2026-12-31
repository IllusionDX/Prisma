#include "paint/clip/clipdatabase.h"

#include <sqlite3.h>

namespace prisma {
namespace {

// Prepares the statement with the parameters bound, or returns null when the SQL does not hold.
sqlite3_stmt* prepare(sqlite3* database, const std::string& sql,
                      const std::vector<int64_t>& parameters) {
    sqlite3_stmt* statement = nullptr;
    if (database == nullptr) return nullptr;
    if (sqlite3_prepare_v2(database, sql.c_str(), -1, &statement, nullptr) != SQLITE_OK)
        return nullptr;
    for (size_t i = 0; i < parameters.size(); ++i)
        sqlite3_bind_int64(statement, int(i) + 1, parameters[i]);
    return statement;
}

} // namespace

ClipDatabase::~ClipDatabase() {
    close();
}

bool ClipDatabase::open(const std::string& path, std::string& error) {
    close();
    if (sqlite3_open_v2(path.c_str(), &database_, SQLITE_OPEN_READONLY, nullptr) != SQLITE_OK) {
        error = database_ != nullptr ? sqlite3_errmsg(database_)
                                     : std::string("cannot open the document database");
        close();
        return false;
    }
    return true;
}

void ClipDatabase::close() {
    if (database_ != nullptr) sqlite3_close(database_);
    database_ = nullptr;
}

bool ClipDatabase::hasTable(const std::string& table) const {
    sqlite3_stmt* statement = prepare(
        database_, "select 1 from sqlite_master where type = 'table' and name = ?1", {});
    if (statement == nullptr) return false;
    sqlite3_bind_text(statement, 1, table.c_str(), -1, SQLITE_TRANSIENT);
    const bool found = sqlite3_step(statement) == SQLITE_ROW;
    sqlite3_finalize(statement);
    return found;
}

bool ClipDatabase::hasColumn(const std::string& table, const std::string& column) const {
    const std::string sql = "select name from pragma_table_info('" + table + "')";
    sqlite3_stmt* statement = prepare(database_, sql, {});
    if (statement == nullptr) return false;
    bool found = false;
    while (sqlite3_step(statement) == SQLITE_ROW) {
        const auto* name = sqlite3_column_text(statement, 0);
        if (name != nullptr && column == reinterpret_cast<const char*>(name)) {
            found = true;
            break;
        }
    }
    sqlite3_finalize(statement);
    return found;
}

int64_t ClipDatabase::integer(const std::string& sql, const std::vector<int64_t>& parameters,
                              int64_t fallback) const {
    sqlite3_stmt* statement = prepare(database_, sql, parameters);
    if (statement == nullptr) return fallback;
    const int64_t value = sqlite3_step(statement) == SQLITE_ROW
                              ? sqlite3_column_int64(statement, 0)
                              : fallback;
    sqlite3_finalize(statement);
    return value;
}

double ClipDatabase::number(const std::string& sql, const std::vector<int64_t>& parameters,
                            double fallback) const {
    sqlite3_stmt* statement = prepare(database_, sql, parameters);
    if (statement == nullptr) return fallback;
    const double value = sqlite3_step(statement) == SQLITE_ROW
                             ? sqlite3_column_double(statement, 0)
                             : fallback;
    sqlite3_finalize(statement);
    return value;
}

std::string ClipDatabase::text(const std::string& sql,
                               const std::vector<int64_t>& parameters) const {
    sqlite3_stmt* statement = prepare(database_, sql, parameters);
    if (statement == nullptr) return std::string();
    std::string value;
    if (sqlite3_step(statement) == SQLITE_ROW) {
        const auto* data = reinterpret_cast<const char*>(sqlite3_column_text(statement, 0));
        const int bytes = sqlite3_column_bytes(statement, 0);
        if (data != nullptr && bytes > 0) value.assign(data, size_t(bytes));
    }
    sqlite3_finalize(statement);
    return value;
}

std::vector<uint8_t> ClipDatabase::blob(const std::string& sql,
                                        const std::vector<int64_t>& parameters) const {
    sqlite3_stmt* statement = prepare(database_, sql, parameters);
    if (statement == nullptr) return {};
    std::vector<uint8_t> value;
    if (sqlite3_step(statement) == SQLITE_ROW) {
        const auto* data = static_cast<const uint8_t*>(sqlite3_column_blob(statement, 0));
        const int bytes = sqlite3_column_bytes(statement, 0);
        if (data != nullptr && bytes > 0) value.assign(data, data + bytes);
    }
    sqlite3_finalize(statement);
    return value;
}

} // namespace prisma
