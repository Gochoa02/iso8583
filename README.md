# Week 10, Day 3 — ISO 8583 Parser (C++17)

## Build

```sh
cmake -S . -B build
cmake --build build
ctest --test-dir build --output-on-failure
```
## Questions

+ A FIXED field contains only five bytes, but its specification requires six. Why is it unsafe to call substr(offset, 6) without first checking the remaining length? Describe a safe bounds check. 

substr() doesnt throw an error when there is less than 6 bytes, it will return a 5 byte string instead. A safe bounds check's purpose is to make sure there are enough bytes to read considering the offset in account.

+ Why can if (offset + length > wire.size()) be an unsafe bounds check when offset and length use std::size_t? Write an equivalent check that avoids integer overflow.

size_t is unsigned, if you go over its limit it will wrap around its max value to a tiny number, bypassing the check. If (offset > wire.size() || length > wire.size() - offset)

+ A function copies 24 incoming bytes into char buffer[16]. Explain the memory-safety violation and how memory corruption might, under some conditions, lead to arbitrary code execution. Name one coding-level defense.

The remaining 8 bytes get written past the end of the buffer, they overwrite adjacent variables, pointers and addresses. Always make sure of the capacity available befor writing into it.

+ A parser allocates std::vector<char> buffer(32) and then calls std::memcpy(buffer.data(), input, declared_length), where declared_length comes from the incoming message. Identify the buffer overflow risk and explain which checks must happen before the copy.

It comes from the incoming message having fewer bytes than declared_length. Make sure the destination fits and the source has enough bytes.

+ A developer writes std::printf(received_text) to log an ISO 8583 field. Explain how an attacker could abuse this format-string injection mistake. Why is std::printf("%s", received_text) safer, and what additional precautions are needed when logging untrusted strings?

the first one allows format specifiers that may be included inside the message and the second one has it hardcoded, so its forced to treat the whole variable as plain character data.
