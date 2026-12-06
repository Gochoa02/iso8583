#include <sqlite3.h>
#include <cstdint>
#include <stdexcept>
#include <string>
#include <string_view>

namespace payment_gateway {

class DatabaseError : public std::runtime_error {
public:
    using std::runtime_error::runtime_error;
};

class Statement;
class Transaction;

class Database {
public:
    explicit Database(const std::string& filename);
    ~Database() noexcept;
    Database(const Database&) = delete;
    Database& operator=(const Database&) = delete;
    Database(Database&&) = delete;
    Database& operator=(Database&&) = delete;

    Statement prepare(const std::string& sql);
    void execute_trusted(const std::string& sql); // Schema/BEGIN/COMMIT only
    Transaction begin_transaction();
    std::int64_t last_insert_id() const;
    int changes() const;
    bool merchant_exists(std::string_view merchant_ref);

private:
    friend class Statement;
    friend class Transaction;
    sqlite3* db_ = nullptr;
};

class Statement {
public:
    ~Statement() noexcept;
    Statement(const Statement&) = delete;
    Statement& operator=(const Statement&) = delete;
    Statement(Statement&& other) noexcept;
    Statement& operator=(Statement&& other) noexcept;

    void bind(int index, std::int64_t value);
    void bind(int index, std::string_view value);
    void bind_null(int index);
    void bind(std::string_view name, std::int64_t value);
    void bind(std::string_view name, std::string_view value);

    bool step();
    std::int64_t column_int64(int column) const;
    std::string column_text(int column) const;
    bool column_is_null(int column) const;
    void reset();

private:
    friend class Database;
    explicit Statement(sqlite3_stmt* statement) noexcept;
    sqlite3_stmt* statement_ = nullptr;
};

class Transaction {
public:
    ~Transaction() noexcept;
    Transaction(const Transaction&) = delete;
    Transaction& operator=(const Transaction&) = delete;
    Transaction(Transaction&& other) noexcept;
    Transaction& operator=(Transaction&& other) noexcept;

    void commit();
    void rollback();

private:
    friend class Database;
    explicit Transaction(Database& database);
    Database* database_ = nullptr;
    bool active_ = false;
};

} // namespace payment_gateway