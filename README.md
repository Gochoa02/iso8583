# ISO8583
GATEWAY SKELETON - TCP Payment Proxy

Compiler: g++
APIs: POSIX sockets

## Instructions
From the project folder containing gateway.cpp and logger.hpp:

g++ -std=c++17 -O2 -Wall -Wextra -Wpedantic -pthread gateway.cpp -o gateway

then, for testing:

python3 test_gateway.py --gateway-cmd './gateway {listen} {authorizer}'

or for usage:

./gateway <listen_ip:port> <authorizer_ip:port>

## CONNECTION OWNERSHIP & CONCURRENCY

The main thread creates, binds, and listens on a single listening socket wrapped in an RAII UniqueFd guard. It runs an infinite accept() loop.
For each accepted client, the main thread spawns a separate thread for this client. Inside each thread, poll() monitors both sockets, recv() reads the available chink and send_all() loops until every byte is written.



test_p1_authorization (__main__.GatewayCase.test_p1_authorization) ... ok
test_p2_reuse_connection (__main__.GatewayCase.test_p2_reuse_connection) ... ok
test_p3_two_clients (__main__.GatewayCase.test_p3_two_clients) ... ok
test_p4_reconnect (__main__.GatewayCase.test_p4_reconnect) ... ok
test_p5_binary_bytes (__main__.GatewayCase.test_p5_binary_bytes) ... ok

----------------------------------------------------------------------
Ran 5 tests in 1.287s

OK