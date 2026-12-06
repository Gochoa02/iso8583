#pragma once
#include <boost/asio.hpp>
#include <array>
#include <chrono>
#include <cstddef>
#include <deque>
#include <memory>
#include <string>
#include <string_view>
#include <unordered_map>
#include "database.hpp"

//changes in libraries, 

namespace payment_gateway {
namespace asio = boost::asio;
using tcp = asio::ip::tcp;
struct ParsedMessage;

class Session : public std::enable_shared_from_this<Session> {
public:
    Session(asio::io_context& io, tcp::endpoint destination);
    tcp::socket& client();
    void start();

private:
    void record_transaction(const ParsedMessage& msg, const char* direction);
    void record_local_decline(const ParsedMessage& msg, std::string_view de39);//
    void read_client();
    void read_authorizer();
    void process_client_frames();//
    void process_authorizer_frames();
    void queue_to_client(std::string framed);//
    void queue_to_authorizer(std::string framed);
    void arm_upstream_timer();//
    static void half_close(tcp::socket& socket);
    void finish_if_done();
    void stop();

    std::unique_ptr<Database> database_;
    tcp::socket client_;
    tcp::socket authorizer_;
    tcp::endpoint destination_;
    asio::steady_timer upstream_timer_; //
    std::array<char, 16384> to_authorizer_{};
    std::array<char, 16384> to_client_{};
    std::string pending_requests_;
    std::string pending_responses_;
    std::deque<std::string> client_write_queue_; //
    std::deque<std::string> authorizer_write_queue_; //
    std::unordered_map<std::string, std::chrono::steady_clock::time_point> request_times_;
    bool client_eof_ = false;
    bool authorizer_eof_ = false;
    bool stopped_ = false;
};

void serve_client(tcp::socket::native_handle_type fd, tcp::endpoint destination);
} // namespace payment_gateway