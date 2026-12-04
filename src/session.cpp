#include "session.hpp"
#include "database.hpp"
#include "logger.hpp"
#include "iso8583_parser.hpp"
#include <chrono>
#include <cstdlib>
#include <ctime>
#include <iomanip>
#include <memory>
#include <sstream>
#include <stdexcept>
#include <string>
#include <algorithm>
#include <unistd.h>
namespace payment_gateway {
void Session::observe_frames(std::string& pending,const char* data,std::size_t size,const char* direction) {
    constexpr std::size_t header_size=2;
    constexpr std::size_t max_frame_size=65535;
    pending.append(data,size);
    static const Iso8583Parser parser{};
    while(pending.size()>=header_size) {
        const auto b0=static_cast<unsigned char>(pending[0]);
        const auto b1=static_cast<unsigned char>(pending[1]);
        const std::size_t length=(static_cast<std::size_t>(b0)<<8U)|b1;
        if(length==0 || length>max_frame_size){log(std::string(direction)+" invalid frame length");pending.clear();return;}
        if(pending.size()-header_size<length)return;
        const std::string payload=pending.substr(header_size,length);
        try {
            const auto message=parser.parse(payload);
            const char* db_path = std::getenv("ISO8583_DB_PATH");
            if (db_path != nullptr && db_path[0] != '\0') {
                try {
                    thread_local std::string current_db_path;
                    thread_local std::unique_ptr<Database> db;
                    if (!db || current_db_path != db_path) {
                        db = std::make_unique<Database>(db_path);
                        current_db_path = db_path;
                    }

                    const std::string stan = message.present[11] ? message.fields[11] : std::string{};
                    const std::string rrn = message.present[37] ? message.fields[37] : std::string{};
                    std::string tx_date;
                    if (message.present[13] && !message.fields[13].empty()) {
                        tx_date = message.fields[13];
                    } else if (message.present[7] && message.fields[7].size() >= 4) {
                        tx_date = message.fields[7].substr(0, 4);
                    }

                    std::string operation;
                    if (message.mti == "0100") operation = "AUTHORIZATION";
                    else if (message.mti == "0200" || message.mti == "0220") operation = "FINANCIAL";
                    else if (message.mti == "0420") operation = "REVERSAL";

                    const bool is_response = (message.mti == "0110" || message.mti == "0210" ||
                                              message.mti == "0230" || message.mti == "0430");

                    if ((!operation.empty() || is_response) && !stan.empty() && !rrn.empty() && !tx_date.empty()) {
                        const auto now = std::chrono::system_clock::now();
                        const std::time_t t = std::chrono::system_clock::to_time_t(now);
                        std::tm tm{};
                        gmtime_r(&t, &tm);
                        std::ostringstream oss;
                        oss << std::put_time(&tm, "%Y-%m-%dT%H:%M:%SZ");
                        const std::string timestamp = oss.str();

                        auto tx = db->begin_transaction();
                        if (!operation.empty()) {
                            auto stmt = db->prepare(
                                "INSERT INTO transactions ("
                                "stan, rrn, transaction_date, cardholder_ref, merchant_ref, "
                                "operation, amount_minor, currency, status, created_at"
                                ") VALUES (?, ?, ?, ?, ?, ?, ?, ?, 'PENDING', ?);"
                            );
                            stmt.bind(1, stan);
                            stmt.bind(2, rrn);
                            stmt.bind(3, tx_date);

                            if (message.present[2] && !message.fields[2].empty()) {
                                const std::string& pan = message.fields[2];
                                const std::string masked = (pan.size() <= 10)
                                    ? std::string(pan.size(), '*')
                                    : pan.substr(0, 6) + std::string(pan.size() - 10, '*') + pan.substr(pan.size() - 4);
                                stmt.bind(4, masked);
                            } else {
                                stmt.bind_null(4);
                            }

                            if (message.present[42]) {
                                std::string merchant = message.fields[42];
                                while (!merchant.empty() && merchant.back() == ' ') {
                                    merchant.pop_back();
                                }
                                stmt.bind(5, merchant);
                            } else {
                                stmt.bind_null(5);
                            }

                            stmt.bind(6, operation);

                            if (message.present[4] && !message.fields[4].empty()) {
                                stmt.bind(7, static_cast<std::int64_t>(std::stoll(message.fields[4])));
                            } else {
                                stmt.bind_null(7);
                            }

                            if (message.present[49] && !message.fields[49].empty()) {
                                stmt.bind(8, message.fields[49]);
                            } else {
                                stmt.bind_null(8);
                            }

                            stmt.bind(9, timestamp);
                            stmt.step();
                        } else {
                            const std::string outcome = message.present[39] ? message.fields[39] : std::string{};
                            const std::string status = (outcome == "00") ? "APPROVED" : "DECLINED";
                            auto stmt = db->prepare(
                                "UPDATE transactions "
                                "SET status = ?, outcome_code = ?, completed_at = ? "
                                "WHERE id = ("
                                "  SELECT id FROM transactions "
                                "  WHERE stan = ? AND rrn = ? AND transaction_date = ? AND status = 'PENDING' "
                                "  ORDER BY id ASC LIMIT 1"
                                ");"
                            );
                            stmt.bind(1, status);
                            if (!outcome.empty()) {
                                stmt.bind(2, outcome);
                            } else {
                                stmt.bind_null(2);
                            }
                            stmt.bind(3, timestamp);
                            stmt.bind(4, stan);
                            stmt.bind(5, rrn);
                            stmt.bind(6, tx_date);
                            stmt.step();
                        }
                        tx.commit();
                    }
                } catch (const std::exception& db_error) {
                    log(std::string(direction) + " persistence error: " + db_error.what());
                }
            }
            const auto count=std::count(message.present.begin(),message.present.end(),true);
            log(std::string(direction)+" ISO8583 MTI="+message.mti+" fields="+std::to_string(count));
        } catch(const ParseError& error) {log(std::string(direction)+" unparsed ISO8583 frame: "+error.what());}
        pending.erase(0,header_size+length);
    }
}
Session::Session(asio::io_context& io,tcp::endpoint destination)
    : client_(io),authorizer_(io),destination_(destination) {}
tcp::socket& Session::client(){return client_;}
void Session::start() {
    boost::system::error_code error;
    authorizer_.connect(destination_,error);
    if(error){log("Authorizer connection failed: "+error.message());stop();return;}
    read_client();read_authorizer();
}
void Session::read_client() {
    auto self=shared_from_this();
    client_.async_read_some(asio::buffer(to_authorizer_),[self](const boost::system::error_code& error,std::size_t bytes){
        if(self->stopped_)return;
        if(error==asio::error::eof){self->client_eof_=true;self->half_close(self->authorizer_);self->finish_if_done();}
        else if(error){self->stop();}
        else {
            self->observe_frames(self->pending_requests_,self->to_authorizer_.data(),bytes,"request");
            asio::async_write(self->authorizer_,asio::buffer(self->to_authorizer_.data(),bytes),[self](const boost::system::error_code& write_error,std::size_t){
                if(write_error)self->stop();
                else if(!self->stopped_)self->read_client();
            });
        }
    });
}
void Session::read_authorizer() {
    auto self=shared_from_this();
    authorizer_.async_read_some(asio::buffer(to_client_),[self](const boost::system::error_code& error,std::size_t bytes){
        if(self->stopped_)return;
        if(error==asio::error::eof){self->authorizer_eof_=true;self->half_close(self->client_);self->finish_if_done();}
        else if(error){self->stop();}
        else {
            self->observe_frames(self->pending_responses_,self->to_client_.data(),bytes,"response");
            asio::async_write(self->client_,asio::buffer(self->to_client_.data(),bytes),[self](const boost::system::error_code& write_error,std::size_t){
                if(write_error)self->stop();
                else if(!self->stopped_)self->read_authorizer();
            });
        }
    });
}
void Session::half_close(tcp::socket& socket) {
    boost::system::error_code ignored;
    socket.shutdown(tcp::socket::shutdown_send,ignored);
}
void Session::finish_if_done(){if(client_eof_ && authorizer_eof_)stop();}
void Session::stop(){
    if(stopped_)return;
    stopped_=true;
    boost::system::error_code ignored;
    client_.close(ignored);
    authorizer_.close(ignored);
}
void serve_client(tcp::socket::native_handle_type fd,tcp::endpoint destination){
    try {
        asio::io_context io;
        auto session=std::make_shared<Session>(io,destination);
        boost::system::error_code error;
        session->client().assign(tcp::v4(),fd,error);
        if(error){::close(fd);throw std::runtime_error("Socket assignment: "+error.message());}
        session->start();io.run();
    }catch(const std::exception& error){log(std::string("Session failure: ")+error.what());}
}
}