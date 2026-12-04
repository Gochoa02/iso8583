#include "database.hpp"

#include <cctype>
#include <limits>
#include <sqlite3.h>
#include <utility>

namespace payment_gateway {

Database::Database(const std::string& filename) : db_(nullptr) {
    const int flags = SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE |
                      SQLITE_OPEN_NOMUTEX | SQLITE_OPEN_URI;
    if (sqlite3_open_v2(filename.c_str(), &db_, flags, nullptr) != SQLITE_OK) {
        std::string err = db_ ? sqlite3_errmsg(db_) : "sqlite3_open_v2 failed";
        sqlite3_close_v2(db_);
        db_ = nullptr;
        throw DatabaseError(err);
    }

    try {
        if (sqlite3_busy_timeout(db_, 5000) != SQLITE_OK) {
            throw DatabaseError(sqlite3_errmsg(db_));
        }
        execute_trusted("PRAGMA foreign_keys = ON;");
        if (!filename.empty() && filename != ":memory:") {
            execute_trusted("PRAGMA journal_mode = WAL;");
        }
    } catch (...) {
        sqlite3_close_v2(db_);
        db_ = nullptr;
        throw;
    }
}
Database::~Database() noexcept {
    sqlite3_close_v2(db_);
}
Statement Database::prepare(const std::string& sql) {
    if (sql.size() > static_cast<std::size_t>(std::numeric_limits<int>::max())) {
        throw DatabaseError("SQL statement too long");
    }

    sqlite3_stmt* stmt = nullptr;
    const char* tail = nullptr;
    if (sqlite3_prepare_v2(db_, sql.data(), static_cast<int>(sql.size()), &stmt, &tail) != SQLITE_OK) {
        sqlite3_finalize(stmt);
        throw DatabaseError(sqlite3_errmsg(db_));
    }

    if (tail) {
        while (*tail && std::isspace(static_cast<unsigned char>(*tail))) {
            ++tail;
        }
        if (*tail != '\0') {
            sqlite3_finalize(stmt);
            throw DatabaseError("Trailing SQL is not allowed");
        }
    }

    if (!stmt) {
        throw DatabaseError("Empty SQL statement");
    }

    return Statement(stmt);
}
void Database::execute_trusted(const std::string& sql) {
    char* err = nullptr;
    if (sqlite3_exec(db_, sql.c_str(), nullptr, nullptr, &err) != SQLITE_OK) {
        std::string msg = err ? err : "sqlite3_exec failed";
        sqlite3_free(err);
        throw DatabaseError(msg);
    }
}
Transaction Database::begin_transaction() {
    execute_trusted("BEGIN IMMEDIATE;");
    return Transaction(*this);
}
std::int64_t Database::last_insert_id() const {
    return sqlite3_last_insert_rowid(db_);
}
int Database::changes() const {
    return sqlite3_changes(db_);
}

Statement::Statement(sqlite3_stmt* statement) noexcept : statement_(statement) {}
Statement::~Statement() noexcept {
    sqlite3_finalize(statement_);
}
Statement::Statement(Statement&& other) noexcept : statement_(other.statement_) {
    other.statement_ = nullptr;
}
Statement& Statement::operator=(Statement&& other) noexcept {
    if (this != &other) {
        sqlite3_finalize(statement_);
        statement_ = other.statement_;
        other.statement_ = nullptr;
    }
    return *this;
}
void Statement::bind(int index, std::int64_t value) {
    if (index < 1 || index > sqlite3_bind_parameter_count(statement_)) {
        throw DatabaseError("Parameter index out of range");
    }
    if (sqlite3_bind_int64(statement_, index, value) != SQLITE_OK) {
        throw DatabaseError(sqlite3_errmsg(sqlite3_db_handle(statement_)));
    }
}
void Statement::bind(int index, std::string_view value) {
    if (index < 1 || index > sqlite3_bind_parameter_count(statement_)) {
        throw DatabaseError("Parameter index out of range");
    }
    if (value.size() > static_cast<std::size_t>(std::numeric_limits<int>::max())) {
        throw DatabaseError("Bound text too long");
    }
    const char* data = value.empty() ? "" : value.data();
    if (sqlite3_bind_text(statement_, index, data, static_cast<int>(value.size()), SQLITE_TRANSIENT) != SQLITE_OK) {
        throw DatabaseError(sqlite3_errmsg(sqlite3_db_handle(statement_)));
    }
}
void Statement::bind_null(int index) {
    if (index < 1 || index > sqlite3_bind_parameter_count(statement_)) {
        throw DatabaseError("Parameter index out of range");
    }
    if (sqlite3_bind_null(statement_, index) != SQLITE_OK) {
        throw DatabaseError(sqlite3_errmsg(sqlite3_db_handle(statement_)));
    }
}
void Statement::bind(std::string_view name, std::int64_t value) {
    const int index = sqlite3_bind_parameter_index(statement_, std::string(name).c_str());
    if (index == 0) {
        throw DatabaseError("Unknown parameter name");
    }
    bind(index, value);
}
void Statement::bind(std::string_view name, std::string_view value) {
    const int index = sqlite3_bind_parameter_index(statement_, std::string(name).c_str());
    if (index == 0) {
        throw DatabaseError("Unknown parameter name");
    }
    bind(index, value);
}
bool Statement::step() {
    const int rc = sqlite3_step(statement_);
    if (rc == SQLITE_ROW) return true;
    if (rc == SQLITE_DONE) return false;
    throw DatabaseError(sqlite3_errmsg(sqlite3_db_handle(statement_)));
}
std::int64_t Statement::column_int64(int column) const {
    return sqlite3_column_int64(statement_, column);
}
std::string Statement::column_text(int column) const {
    const auto* text = reinterpret_cast<const char*>(sqlite3_column_text(statement_, column));
    if (!text) return {};
    return std::string(text, static_cast<std::size_t>(sqlite3_column_bytes(statement_, column)));
}
bool Statement::column_is_null(int column) const {
    return sqlite3_column_type(statement_, column) == SQLITE_NULL;
}
void Statement::reset() {
    sqlite3_reset(statement_);
    if (sqlite3_clear_bindings(statement_) != SQLITE_OK) {
        throw DatabaseError(sqlite3_errmsg(sqlite3_db_handle(statement_)));
    }
}

Transaction::Transaction(Database& database) : database_(&database), active_(true) {}
Transaction::~Transaction() noexcept {
    if (active_) {
        try { database_->execute_trusted("ROLLBACK;"); } catch (...) {}
    }
}
Transaction::Transaction(Transaction&& other) noexcept
    : database_(other.database_), active_(other.active_) {
    other.database_ = nullptr; other.active_ = false;
}
Transaction& Transaction::operator=(Transaction&& other) noexcept {
    if (this != &other) {
        if (active_) {
            try { database_->execute_trusted("ROLLBACK;"); } catch (...) {}
        }
        database_ = other.database_; active_ = other.active_;
        other.database_ = nullptr; other.active_ = false;
    }
    return *this;
}
void Transaction::commit() {
    if (!active_) throw DatabaseError("Transaction is not active");
    database_->execute_trusted("COMMIT;");
    active_ = false;
}
void Transaction::rollback() {
    if (!active_) throw DatabaseError("Transaction is not active");
    active_ = false;
    database_->execute_trusted("ROLLBACK;");
}

} // namespace payment_gateway