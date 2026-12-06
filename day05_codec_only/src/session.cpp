#include "session.hpp"
#include "logger.hpp"
#include "iso8583_parser.hpp"
#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <ctime>
#include <memory>
#include <stdexcept>
#include <string>
#include <string_view>
#include <functional>

namespace payment_gateway {
namespace {

std::string now_utc() {
    const auto t = std::time(nullptr);
    std::tm tm{};
    gmtime_r(&t, &tm);
    char buffer[32];
    std::strftime(buffer, sizeof(buffer), "%Y-%m-%dT%H:%M:%SZ", &tm);
    return buffer;
}

std::string transaction_date(const std::string& mmdd) {
    if (mmdd.size() != 4 || mmdd.find_first_not_of("0123456789") != std::string::npos)
        throw DatabaseError("invalid transaction date");
    const int mm = std::stoi(mmdd.substr(0, 2)), dd = std::stoi(mmdd.substr(2, 2));
    if (mm < 1 || mm > 12 || dd < 1 || dd > 31) throw DatabaseError("invalid transaction date");
    std::time_t current = std::time(nullptr);
    std::tm now{};
    gmtime_r(&current, &now);
    std::tm candidate = now;
    candidate.tm_mon = mm - 1;
    candidate.tm_mday = dd;
    candidate.tm_hour = 12;
    candidate.tm_min = 0;
    candidate.tm_sec = 0;
    candidate.tm_isdst = 0;
    std::time_t timestamp = timegm(&candidate);
    if (timestamp > current + 15552000) candidate.tm_year -= 1;
    else if (timestamp < current - 15552000) candidate.tm_year += 1;
    candidate.tm_hour = 12;
    timestamp = timegm(&candidate);
    std::tm checked{};
    gmtime_r(&timestamp, &checked);
    if (checked.tm_mon != mm - 1 || checked.tm_mday != dd) throw DatabaseError("invalid transaction date");
    char result[11];
    std::strftime(result, sizeof(result), "%Y-%m-%d", &checked);
    return result;
}

std::string right_trim(std::string v) {
    while (!v.empty() && v.back() == ' ') v.pop_back();
    return v;
}

std::string frame_payload(std::string_view payload) {
    std::string out;
    out.reserve(2 + payload.size());
    const auto len = static_cast<std::uint16_t>(payload.size());
    out.push_back(static_cast<char>((len >> 8U) & 0xFFU));
    out.push_back(static_cast<char>(len & 0xFFU));
    out.append(payload.data(), payload.size());
    return out;
}

int env_timeout_ms(const char* name, int fallback_ms) {
    if (const char* env = std::getenv(name); env && *env) {
        const int v = std::atoi(env);
        if (v > 0) return v;
    }
    return fallback_ms;
}

enum class PolicyAction { Allow, Decline, TechnicalError };

struct PolicyResult {
    PolicyAction action = PolicyAction::Allow;
    std::string de39;
    std::string reason;
};

bool passes_luhn(std::string_view pan) {
    if (pan.size() < 13 || pan.size() > 19) return false;
    int sum = 0;
    bool alt = false;
    for (auto it = pan.rbegin(); it != pan.rend(); ++it) {
        if (*it < '0' || *it > '9') return false;
        int d = *it - '0';
        if (alt) {
            d *= 2;
            if (d > 9) d -= 9;
        }
        sum += d;
        alt = !alt;
    }
    return (sum % 10) == 0;
}

bool valid_amount_below_limit(std::string_view de4) {
    if (de4.empty() || de4.find_first_not_of("0123456789") != std::string_view::npos) return false;
    try {
        const std::int64_t minor = std::stoll(std::string(de4));
        return minor >= 0 && minor < 1000000;
    } catch (...) {
        return false;
    }
}

PolicyResult evaluate_policy(const ParsedMessage& msg, Database* db) {
    if (!msg.present[4] || !msg.present[2] || !msg.present[42]) {
        return {PolicyAction::Decline, "30", "missing_required_field"};
    }
    if (!valid_amount_below_limit(msg.fields[4])) {
        return {PolicyAction::Decline, "61", "amount_exceeds_limit"};
    }
    if (!passes_luhn(msg.fields[2])) {
        return {PolicyAction::Decline, "14", "invalid_pan"};
    }
    if (msg.fields[42].size() != 15) {
        return {PolicyAction::Decline, "03", "unregistered_merchant"};
    }
    if (!db) {
        return {PolicyAction::TechnicalError, "", "database_unavailable"};
    }
    try {
        if (!db->merchant_exists(msg.fields[42])) {
            return {PolicyAction::Decline, "03", "unregistered_merchant"};
        }
    } catch (const std::exception&) {
        return {PolicyAction::TechnicalError, "", "database_lookup_failed"};
    }
    return {PolicyAction::Allow, "", "allowed"};
}

std::string build_local_response(const Iso8583Parser& parser, const ParsedMessage& req, std::string_view de39) {
    ParsedMessage reply = req;
    reply.mti = (req.mti == "0100") ? "0110" : "0210";
    // Strip sensitive/request-only fields before composing reply
    for (unsigned sensitive : {35U, 45U, 52U, 53U, 55U}) {
        reply.present[sensitive] = false;
        reply.fields[sensitive].clear();
    }
    reply.present[39] = true;
    reply.fields[39] = std::string(de39);
    return parser.compose(reply);
}

std::string correlation_key(const ParsedMessage& msg) {
    if (!msg.present[11] || !msg.present[37] || !msg.present[13]) return {};
    return msg.fields[11] + "|" + msg.fields[37] + "|" + msg.fields[13];
}

} // namespace

void Session::record_transaction(const ParsedMessage& msg, const char* direction) {
    if (!database_) return;
    static constexpr struct { const char* req; const char* response; const char* op; } types[] = {
        {"0100", "0110", "AUTHORIZATION"},
        {"0200", "0210", "FINANCIAL"},
        {"0220", "0230", "ADVICE"},
        {"0420", "0430", "REVERSAL"}
    };
    const bool is_request = std::string(direction) == "request";
    const char* operation = nullptr;
    for (const auto& type : types) {
        if (msg.mti == (is_request ? type.req : type.response)) {
            operation = type.op;
            break;
        }
    }
    if (!operation) return;
    if (!msg.present[11] || !msg.present[37] || !msg.present[13]) return;
    const std::string& stan = msg.fields[11];
    const std::string& rrn = msg.fields[37];
    const std::string day = transaction_date(msg.fields[13]);
    auto tx = database_->begin_transaction();
    if (is_request) {
        auto existing = database_->prepare(
            "SELECT id FROM transactions WHERE stan=:stan AND rrn=:rrn "
            "AND transaction_date=:day AND operation=:operation LIMIT 1");
        existing.bind(":stan", std::string_view(stan));
        existing.bind(":rrn", std::string_view(rrn));
        existing.bind(":day", std::string_view(day));
        existing.bind(":operation", std::string_view(operation));
        if (existing.step()) { tx.commit(); return; }
        if (!msg.present[4]) return;
        const auto amount = static_cast<std::int64_t>(std::stoll(msg.fields[4]));
        auto insert = database_->prepare(
            "INSERT INTO transactions(stan,rrn,transaction_date,cardholder_ref,merchant_ref,"
            "operation,amount_minor,currency,status,outcome_code,created_at,completed_at) "
            "VALUES(:stan,:rrn,:day,NULL,:merchant,:op,:amount,:currency,'PENDING',NULL,:created,NULL)");
        insert.bind(":stan", std::string_view(stan));
        insert.bind(":rrn", std::string_view(rrn));
        insert.bind(":day", std::string_view(day));
        insert.bind(":merchant", std::string_view(msg.present[42] ? right_trim(msg.fields[42]) : ""));
        insert.bind(":op", std::string_view(operation));
        insert.bind(":amount", amount);
        insert.bind(":currency", std::string_view(msg.present[49] ? msg.fields[49] : ""));
        const std::string received = now_utc();
        insert.bind(":created", std::string_view(received));
        (void)insert.step();
    } else {
        if (!msg.present[39]) return;
        auto update = database_->prepare(
            "UPDATE transactions SET status=:status, outcome_code=:code, completed_at=:completed "
            "WHERE id=(SELECT id FROM transactions WHERE stan=:stan AND rrn=:rrn "
            "AND transaction_date=:day AND operation=:operation ORDER BY id DESC LIMIT 1) "
            "AND status='PENDING'");
        const std::string status = msg.fields[39] == "00" ? "APPROVED" : "DECLINED";
        update.bind(":status", std::string_view(status));
        update.bind(":code", std::string_view(msg.fields[39]));
        const std::string completed = now_utc();
        update.bind(":completed", std::string_view(completed));
        update.bind(":stan", std::string_view(stan));
        update.bind(":rrn", std::string_view(rrn));
        update.bind(":day", std::string_view(day));
        update.bind(":operation", std::string_view(operation));
        (void)update.step();
    }
    tx.commit();
}

void Session::record_local_decline(const ParsedMessage& msg, std::string_view de39) {
    if (!database_) return;
    if (!msg.present[11] || !msg.present[37] || !msg.present[13]) return;
    const char* operation = (msg.mti == "0100") ? "AUTHORIZATION"
                          : (msg.mti == "0200") ? "FINANCIAL"
                                                : nullptr;
    if (!operation) return;

    const std::string& stan = msg.fields[11];
    const std::string& rrn = msg.fields[37];
    const std::string day = transaction_date(msg.fields[13]);
    const std::string ts = now_utc();

    std::int64_t amount = 0;
    if (msg.present[4] && msg.fields[4].find_first_not_of("0123456789") == std::string::npos) {
        try { amount = std::stoll(msg.fields[4]); } catch (...) { amount = 0; }
    }

    auto tx = database_->begin_transaction();
    auto existing = database_->prepare(
        "SELECT id FROM transactions WHERE stan=:stan AND rrn=:rrn "
        "AND transaction_date=:day AND operation=:operation ORDER BY id DESC LIMIT 1");
    existing.bind(":stan", std::string_view(stan));
    existing.bind(":rrn", std::string_view(rrn));
    existing.bind(":day", std::string_view(day));
    existing.bind(":operation", std::string_view(operation));

    if (existing.step()) {
        const auto id = existing.column_int64(0);
        auto update = database_->prepare(
            "UPDATE transactions SET status='DECLINED', outcome_code=:code, completed_at=:completed WHERE id=:id");
        update.bind(":code", de39);
        update.bind(":completed", std::string_view(ts));
        update.bind(":id", id);
        (void)update.step();
    } else {
        auto insert = database_->prepare(
            "INSERT INTO transactions(stan,rrn,transaction_date,cardholder_ref,merchant_ref,"
            "operation,amount_minor,currency,status,outcome_code,created_at,completed_at) "
            "VALUES(:stan,:rrn,:day,NULL,:merchant,:op,:amount,:currency,'DECLINED',:code,:created,:completed)");
        insert.bind(":stan", std::string_view(stan));
        insert.bind(":rrn", std::string_view(rrn));
        insert.bind(":day", std::string_view(day));
        insert.bind(":merchant", std::string_view(msg.present[42] ? right_trim(msg.fields[42]) : ""));
        insert.bind(":op", std::string_view(operation));
        insert.bind(":amount", amount);
        insert.bind(":currency", std::string_view(msg.present[49] ? msg.fields[49] : ""));
        insert.bind(":code", de39);
        insert.bind(":created", std::string_view(ts));
        insert.bind(":completed", std::string_view(ts));
        (void)insert.step();
    }
    tx.commit();
}

void Session::process_client_frames() {
    constexpr std::size_t header_size = 2;
    constexpr std::size_t max_frame_size = 65535;
    static const Iso8583Parser parser{};

    while (pending_requests_.size() >= header_size && !stopped_) {
        const auto b0 = static_cast<unsigned char>(pending_requests_[0]);
        const auto b1 = static_cast<unsigned char>(pending_requests_[1]);
        const std::size_t length = (static_cast<std::size_t>(b0) << 8U) | b1;

        if (length == 0 || length > max_frame_size) {
            log("request invalid frame length");
            stop();
            return;
        }
        if (pending_requests_.size() - header_size < length) return;

        const auto start_tp = std::chrono::steady_clock::now();
        const std::string raw_frame = pending_requests_.substr(0, header_size + length);
        const std::string payload = pending_requests_.substr(header_size, length);
        pending_requests_.erase(0, header_size + length);

        ParsedMessage msg;
        try {
            msg = parser.parse(payload);
        } catch (const ParseError&) {
            log("request unparsed ISO8583 frame");
            stop();
            return;
        }

        const auto field_count = std::count(msg.present.begin(), msg.present.end(), true);
        log("request ISO8583 MTI=" + msg.mti + " fields=" + std::to_string(field_count));

        if (msg.mti != "0100" && msg.mti != "0200") {
            try { record_transaction(msg, "request"); }
            catch (const std::exception& e) { log(std::string("Database persistence failed: ") + e.what()); }
            queue_to_authorizer(raw_frame);
            continue;
        }

        const PolicyResult decision = evaluate_policy(msg, database_.get());

        if (decision.action == PolicyAction::TechnicalError) {
            log("request technical failure: " + decision.reason);
            stop();
            return;
        }

        if (decision.action == PolicyAction::Decline) {
            if (!msg.present[11] || !msg.present[37] || !msg.present[13]) {
                log("request missing correlation fields for local reply");
                stop();
                return;
            }
            try {
                const std::string reply_wire = build_local_response(parser, msg, decision.de39);
                try { record_local_decline(msg, decision.de39); }
                catch (const std::exception& e) { log(std::string("Database persistence failed: ") + e.what()); }

                queue_to_client(frame_payload(reply_wire));
                const auto elapsed_ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                    std::chrono::steady_clock::now() - start_tp).count();
                log("outcome=LOCAL_DECLINE mti=" + msg.mti + " de39=" + decision.de39 +
                    " reason=" + decision.reason + " elapsed_ms=" + std::to_string(elapsed_ms));
            } catch (const std::exception&) {
                log("request failed to compose local decline");
                stop();
                return;
            }
            continue;
        }

        try { record_transaction(msg, "request"); }
        catch (const std::exception& e) { log(std::string("Database persistence failed: ") + e.what()); }

        const std::string key = correlation_key(msg);
        if (!key.empty()) request_times_[key] = start_tp;
        queue_to_authorizer(raw_frame);
    }
}

void Session::process_authorizer_frames() {
    constexpr std::size_t header_size = 2;
    constexpr std::size_t max_frame_size = 65535;
    static const Iso8583Parser parser{};

    while (pending_responses_.size() >= header_size && !stopped_) {
        const auto b0 = static_cast<unsigned char>(pending_responses_[0]);
        const auto b1 = static_cast<unsigned char>(pending_responses_[1]);
        const std::size_t length = (static_cast<std::size_t>(b0) << 8U) | b1;

        if (length == 0 || length > max_frame_size) {
            log("response invalid frame length");
            stop();
            return;
        }
        if (pending_responses_.size() - header_size < length) return;

        const std::string raw_frame = pending_responses_.substr(0, header_size + length);
        const std::string payload = pending_responses_.substr(header_size, length);
        pending_responses_.erase(0, header_size + length);

        try {
            const auto msg = parser.parse(payload);
            try { record_transaction(msg, "response"); }
            catch (const std::exception& e) { log(std::string("Database persistence failed: ") + e.what()); }

            const auto count = std::count(msg.present.begin(), msg.present.end(), true);
            log("response ISO8583 MTI=" + msg.mti + " fields=" + std::to_string(count));

            const std::string key = correlation_key(msg);
            if (!key.empty()) {
                if (const auto it = request_times_.find(key); it != request_times_.end()) {
                    const auto elapsed_ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                        std::chrono::steady_clock::now() - it->second).count();
                    const std::string code = msg.present[39] ? msg.fields[39] : "NA";
                    log("outcome=FORWARDED mti=" + msg.mti + " de39=" + code +
                        " elapsed_ms=" + std::to_string(elapsed_ms));
                    request_times_.erase(it);
                }
            }
            if (request_times_.empty()) upstream_timer_.cancel();
        } catch (const ParseError&) {
            log("response unparsed ISO8583 frame");
            stop();
            return;
        }

        queue_to_client(raw_frame);
    }
}

void Session::arm_upstream_timer() {
    const int timeout_ms = env_timeout_ms("ISO8583_UPSTREAM_TIMEOUT_MS", 5000);
    upstream_timer_.expires_after(std::chrono::milliseconds(timeout_ms));
    auto self = shared_from_this();
    upstream_timer_.async_wait([self](const boost::system::error_code& ec) {
        if (!ec && !self->stopped_) {
            log("outcome=UPSTREAM_TIMEOUT");
            self->stop();
        }
    });
}

void Session::queue_to_client(std::string framed) {
    const bool idle = client_write_queue_.empty();
    client_write_queue_.push_back(std::move(framed));
    if (!idle) return;

    auto self = shared_from_this();
    asio::async_write(client_, asio::buffer(client_write_queue_.front()),
        [self](const boost::system::error_code& ec, std::size_t) {
            if (ec || self->stopped_) { self->stop(); return; }
            self->client_write_queue_.pop_front();
            if (!self->client_write_queue_.empty()) {
                std::string next = std::move(self->client_write_queue_.front());
                self->client_write_queue_.pop_front();
                self->queue_to_client(std::move(next));
            } else if (self->authorizer_eof_) {
                self->half_close(self->client_);
                self->finish_if_done();
            }
        });
}

void Session::queue_to_authorizer(std::string framed) {
    const bool idle = authorizer_write_queue_.empty();
    authorizer_write_queue_.push_back(std::move(framed));
    arm_upstream_timer();
    if (!idle) return;

    auto self = shared_from_this();
    asio::async_write(authorizer_, asio::buffer(authorizer_write_queue_.front()),
        [self](const boost::system::error_code& ec, std::size_t) {
            if (ec || self->stopped_) { self->stop(); return; }
            self->authorizer_write_queue_.pop_front();
            if (!self->authorizer_write_queue_.empty()) {
                std::string next = std::move(self->authorizer_write_queue_.front());
                self->authorizer_write_queue_.pop_front();
                self->queue_to_authorizer(std::move(next));
            } else if (self->client_eof_) {
                self->half_close(self->authorizer_);
                self->finish_if_done();
            }
        });
}

Session::Session(asio::io_context& io, tcp::endpoint destination)
    : client_(io), authorizer_(io), destination_(destination), upstream_timer_(io) {
    const char* path = std::getenv("ISO8583_DB_PATH");
    if (path && *path) {
        try { database_ = std::make_unique<Database>(path); }
        catch (const std::exception& error) { log(std::string("Database unavailable: ") + error.what()); }
    }
}

tcp::socket& Session::client() { return client_; }

void Session::start() {
    boost::system::error_code error;
    authorizer_.connect(destination_, error);
    if (error) { log("Authorizer connection failed: " + error.message()); stop(); return; }
    read_client();
    read_authorizer();
}

void Session::read_client() {
    auto self = shared_from_this();
    client_.async_read_some(asio::buffer(to_authorizer_), [self](const boost::system::error_code& error, std::size_t bytes) {
        if (self->stopped_) return;
        if (error == asio::error::eof) {
            if (!self->pending_requests_.empty()) {
                log("request truncated frame at EOF");
                self->stop();
                return;
            }
            self->client_eof_ = true;
            if (self->authorizer_write_queue_.empty()) {
                self->half_close(self->authorizer_);
                self->finish_if_done();
            }
        } else if (error) {
            self->stop();
        } else {
            self->pending_requests_.append(self->to_authorizer_.data(), bytes);
            self->process_client_frames();
            if (!self->stopped_) self->read_client();
        }
    });
}

void Session::read_authorizer() {
    auto self = shared_from_this();
    authorizer_.async_read_some(asio::buffer(to_client_), [self](const boost::system::error_code& error, std::size_t bytes) {
        if (self->stopped_) return;
        if (error == asio::error::eof) {
            if (!self->pending_responses_.empty()) {
                log("response truncated frame at EOF");
                self->stop();
                return;
            }
            self->authorizer_eof_ = true;
            if (self->client_write_queue_.empty()) {
                self->half_close(self->client_);
                self->finish_if_done();
            }
        } else if (error) {
            self->stop();
        } else {
            self->pending_responses_.append(self->to_client_.data(), bytes);
            self->process_authorizer_frames();
            if (!self->stopped_) self->read_authorizer();
        }
    });
}

void Session::half_close(tcp::socket& socket) {
    boost::system::error_code ignored;
    socket.shutdown(tcp::socket::shutdown_send, ignored);
}

void Session::finish_if_done() {
    if (client_eof_ && authorizer_eof_) stop();
}

void Session::stop() {
    if (stopped_) return;
    stopped_ = true;
    upstream_timer_.cancel();
    boost::system::error_code ignored;
    client_.close(ignored);
    authorizer_.close(ignored);
}

void serve_client(tcp::socket::native_handle_type fd, tcp::endpoint destination) {
    try {
        asio::io_context io;
        auto session = std::make_shared<Session>(io, destination);
        boost::system::error_code error;
        session->client().assign(tcp::v4(), fd, error);
        if (error) { ::close(fd); throw std::runtime_error("Socket assignment: " + error.message()); }
        session->start();
        io.run();
    } catch (const std::exception& error) {
        log(std::string("Session failure: ") + error.what());
    }
}

} // namespace payment_gateway