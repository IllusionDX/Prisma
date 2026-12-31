#ifndef PRISMA_PAINT_CLIP_CLIPDATABASE_H
#define PRISMA_PAINT_CLIP_CLIPDATABASE_H

#include <cstdint>
#include <string>
#include <vector>

struct sqlite3;

namespace prisma {

// The document database: a read-only SQLite connection over the `CHNKSQLi` payload spilled to a
// temporary file (SQLite opens files, not buffers). Column sets change between Clip Studio
// versions, so the queries ask the schema: a column position means nothing.
class ClipDatabase {
public:
    ClipDatabase() = default;
    ~ClipDatabase();
    ClipDatabase(const ClipDatabase&) = delete;
    ClipDatabase& operator=(const ClipDatabase&) = delete;

    bool open(const std::string& path, std::string& error);
    void close();
    sqlite3* handle() const { return database_; }

    bool hasTable(const std::string& table) const;
    bool hasColumn(const std::string& table, const std::string& column) const;

    // The first column of the first row, as the type asked for; the fallback when the query
    // fails or returns nothing.
    int64_t integer(const std::string& sql, const std::vector<int64_t>& parameters = {},
                    int64_t fallback = 0) const;
    double number(const std::string& sql, const std::vector<int64_t>& parameters = {},
                  double fallback = 0.0) const;
    std::string text(const std::string& sql, const std::vector<int64_t>& parameters = {}) const;
    std::vector<uint8_t> blob(const std::string& sql,
                              const std::vector<int64_t>& parameters = {}) const;

private:
    sqlite3* database_ = nullptr;
};

} // namespace prisma

#endif // PRISMA_PAINT_CLIP_CLIPDATABASE_H
