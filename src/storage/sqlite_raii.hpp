#pragma once

#include <sqlite3.h>

#include <cstdint>
#include <limits>
#include <memory>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>

namespace weakkey::storage {

class SqliteDb {
 public:
  enum class Access { ReadWriteCreate, ReadOnly };

  explicit SqliteDb(const std::string& path, Access access = Access::ReadWriteCreate) {
    sqlite3* raw = nullptr;
    const int flags = access == Access::ReadOnly ? SQLITE_OPEN_READONLY : SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE;
    const int status = sqlite3_open_v2(path.c_str(), &raw, flags | SQLITE_OPEN_FULLMUTEX, nullptr);
    handle_ = std::shared_ptr<sqlite3>(raw, sqlite3_close_v2);
    if (status != SQLITE_OK) {
      throw std::runtime_error("Open SQLite database: " +
                               std::string(raw ? sqlite3_errmsg(raw) : sqlite3_errstr(status)));
    }
    check(sqlite3_busy_timeout(raw, 5000), "Set SQLite busy timeout");
    exec("PRAGMA foreign_keys = ON");
  }

  SqliteDb(const SqliteDb&) = delete;
  SqliteDb& operator=(const SqliteDb&) = delete;
  SqliteDb(SqliteDb&&) noexcept = default;
  SqliteDb& operator=(SqliteDb&&) noexcept = default;

  sqlite3* handle() const { return handle_.get(); }

  void exec(std::string_view sql) const {
    execute(handle(), sql);
  }

  int changes() const { return sqlite3_changes(handle()); }

  // Serialize multi-statement operations on the same connection. SQLite's
  // full-mutex connections allow statements to enter this mutex recursively.
  auto lockConnection() const {
    auto* mutex = sqlite3_db_mutex(handle());
    sqlite3_mutex_enter(mutex);
    return std::unique_ptr<sqlite3_mutex, decltype(&sqlite3_mutex_leave)>(mutex, sqlite3_mutex_leave);
  }

  void check(int status, const char* action) const {
    check(handle(), status, action);
  }

 private:
  friend class SqliteStmt;
  friend class SqliteTransaction;

  static void check(sqlite3* db, int status, const char* action) {
    if (status != SQLITE_OK) throw std::runtime_error(std::string(action) + ": " + sqlite3_errmsg(db));
  }

  static void execute(sqlite3* db, std::string_view sql) {
    char* message = nullptr;
    const int status = sqlite3_exec(db, std::string(sql).c_str(), nullptr, nullptr, &message);
    const std::unique_ptr<char, decltype(&sqlite3_free)> error(message, sqlite3_free);
    if (status != SQLITE_OK) {
      throw std::runtime_error("Execute SQLite SQL: " +
                               std::string(message ? message : sqlite3_errmsg(db)));
    }
  }

  std::shared_ptr<sqlite3> handle_;
};

class SqliteStmt {
 public:
  SqliteStmt(const SqliteDb& db, std::string_view sql) : db_(db.handle_) {
    if (sql.size() > static_cast<std::size_t>(std::numeric_limits<int>::max())) {
      throw std::length_error("SQLite statement is too long");
    }
    sqlite3_stmt* raw = nullptr;
    db.check(sqlite3_prepare_v2(db.handle(), sql.data(), static_cast<int>(sql.size()), &raw, nullptr),
             "Prepare SQLite statement");
    if (!raw) throw std::invalid_argument("Expected a SQLite statement");
    statement_.reset(raw);
  }

  SqliteStmt(const SqliteStmt&) = delete;
  SqliteStmt& operator=(const SqliteStmt&) = delete;
  SqliteStmt(SqliteStmt&&) noexcept = default;
  SqliteStmt& operator=(SqliteStmt&& other) noexcept {
    if (this != &other) {
      statement_ = std::move(other.statement_);
      db_ = std::move(other.db_);
    }
    return *this;
  }

  void bind(int index, std::string_view value) {
    check(sqlite3_bind_text64(handle(), index, value.empty() ? "" : value.data(),
                              value.size(), SQLITE_TRANSIENT, SQLITE_UTF8), "Bind SQLite text");
  }
  void bind(int index, const char* value) { bind(index, std::string_view(value)); }
  void bind(int index, int value) {
    check(sqlite3_bind_int(handle(), index, value), "Bind SQLite integer");
  }
  void bind(int index, std::int64_t value) {
    check(sqlite3_bind_int64(handle(), index, value), "Bind SQLite integer");
  }
  void bind(int index, double value) {
    check(sqlite3_bind_double(handle(), index, value), "Bind SQLite real");
  }
  void bindNull(int index) {
    check(sqlite3_bind_null(handle(), index), "Bind SQLite null");
  }

  bool step() {
    const int status = sqlite3_step(handle());
    if (status == SQLITE_ROW) return true;
    if (status == SQLITE_DONE) return false;
    check(status, "Step SQLite statement");
    return false;
  }

  void reset() {
    check(sqlite3_reset(handle()), "Reset SQLite statement");
    check(sqlite3_clear_bindings(handle()), "Clear SQLite bindings");
  }

  bool isNull(int column) const { return sqlite3_column_type(handle(), column) == SQLITE_NULL; }
  int columnInt(int column) const { return sqlite3_column_int(handle(), column); }
  std::int64_t columnInt64(int column) const { return sqlite3_column_int64(handle(), column); }
  double columnDouble(int column) const { return sqlite3_column_double(handle(), column); }
  std::string columnText(int column) const {
    const auto* text = sqlite3_column_text(handle(), column);
    return text ? std::string(reinterpret_cast<const char*>(text),
                              static_cast<std::size_t>(sqlite3_column_bytes(handle(), column))) : std::string{};
  }

 private:
  sqlite3_stmt* handle() const { return statement_.get(); }
  void check(int status, const char* action) const {
    SqliteDb::check(db_.get(), status, action);
  }

  std::shared_ptr<sqlite3> db_;
  std::unique_ptr<sqlite3_stmt, decltype(&sqlite3_finalize)> statement_{nullptr, sqlite3_finalize};
};

class SqliteTransaction {
 public:
  explicit SqliteTransaction(const SqliteDb& db) : db_(db.handle_) {
    SqliteDb::execute(db_.get(), "BEGIN IMMEDIATE");
  }

  ~SqliteTransaction() { rollback(); }
  SqliteTransaction(const SqliteTransaction&) = delete;
  SqliteTransaction& operator=(const SqliteTransaction&) = delete;
  SqliteTransaction(SqliteTransaction&&) noexcept = default;
  SqliteTransaction& operator=(SqliteTransaction&& other) noexcept {
    if (this != &other) {
      rollback();
      db_ = std::move(other.db_);
    }
    return *this;
  }

  void commit() {
    if (!db_) throw std::logic_error("SQLite transaction is no longer active");
    SqliteDb::execute(db_.get(), "COMMIT");
    db_.reset();
  }

  void rollback() noexcept {
    if (!db_) return;
    sqlite3_exec(db_.get(), "ROLLBACK", nullptr, nullptr, nullptr);
    db_.reset();
  }

 private:
  std::shared_ptr<sqlite3> db_;
};

} // namespace weakkey::storage
