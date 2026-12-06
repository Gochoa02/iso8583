# Day 5 public gateway tests

Run these tests from the package's `student/` directory.
The script reuses the Python standard-library network/SQLite fixture in
`day05_codec_only/tests/public/test_persistence.py`.

Build your gateway and run:

    python3 public_tests/test_day05_gateway.py \
      --gateway ./day05_codec_only/build/gateway

Run one scenario with `--case amount`, `--case luhn`, `--case merchant`,
`--case allowed`, `--case fragments`, `--case precedence`, `--case missing`,
or `--case bad_bitmap`.

The tests create temporary databases and loopback sockets. They do not
modify a student's existing transactions database.

## QUESTIONS

+ Why can a gateway reject a request locally while an upstream authorization remains necessary for allowed requests?
  
The gateway can catch violations without external calls, saving latency and stream load. The upstream authorizer holds the necessary information such as balance, card status and fraud checks to approve a transaction.

+ Explain how backpressure differs from a transaction policy check.
  
Backpressure protects system stability and capacity by slowing down, queueing or rejecting load when the gateway, database or upstream is overwhelmed. A transaction policy happens regardless of how busy the system is.

+ Why should policy evaluation return an explicit result and reason instead of mixing database writes into every rule?
  
Guarantees a single consistent persistence path and separates business declines from the technical ones.


+ What is the risk of treating an SQL lookup failure as “merchant not registered”?
  
It masks infrastructure failures as business declines.


+ Why is a monotonic clock preferable to wall-clock time when measuring gateway latency?
  
Monotonic clock moves at a steady rate and never resets, bringing accurate time measurements, unlike the wall-clock time, which may be jumpy due tu syncs, leap seconds and latency.
