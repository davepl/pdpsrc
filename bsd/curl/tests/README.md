# curl regression tests

Run `make test` from `bsd/curl` on a modern host with Python 3 and a C
compiler. The tests compile temporary client binaries and use local HTTP
and FTP servers; they need no external services or Python packages.
They do not overwrite the project executable.

Set `CC` to select a compiler. To exercise an existing build, including an
AddressSanitizer/UndefinedBehaviorSanitizer build, set `CURL_TEST_BINARY`
to its absolute path before running the tests. `PYTHON` may be overridden
on the make command line.

The suites cover request methods, headers, authentication, redirects,
HTTP framing and malformed replies, URL and option validation, FTP
commands and reply parsing, directory listings, output handling, and overall
timeouts. FTP listing tests cover login and absolute directories, escaped
paths, output options, transfer failures, and size limits.
The bounded HTTP line reader rejects status/header/chunk lines that do
not fit its 1024-byte buffer instead of silently truncating them.

The defensive regressions also cover cross-origin metadata isolation,
POST replay refusal, proxy authentication, request framing consistency,
bounded header and FTP reply blocks, chunk-extension syntax, FTP Telnet
quoting, safe named output, missing standard descriptors, blocked pipes,
argument masking, and `--max-filesize` for each body framing mode.

`test_parser_safety.py` builds a separate C harness. It checks 30,000 seeded
URL/decoder/numeric cases with guards and round-trip invariants, 3,010 path
normalization cases against an independent segment model, idempotence, and
the RFC 3986 reference-resolution examples. This is repeatable randomized
testing, not a claim of exhaustive input coverage.

To instrument both the executable and parser harness on a modern host:

```sh
test_build=$(mktemp -d)
cc -std=gnu89 -O1 -g -Wno-deprecated-non-prototype \
  -fsanitize=address,undefined -fno-omit-frame-pointer \
  curl.c -o "$test_build/curl"
CURL_TEST_BINARY="$test_build/curl" \
CURL_PARSER_CFLAGS='-fsanitize=address,undefined -fno-omit-frame-pointer' \
ASAN_OPTIONS=detect_leaks=0 UBSAN_OPTIONS=halt_on_error=1 make test
```

LeakSanitizer is disabled here because it is unavailable on the development
Mac; address and undefined-behavior instrumentation remain enabled. The
`/dev/full` check is skipped where that device is unavailable; portable
file-size-limit and broken-pipe tests still exercise output errors.

The manual page documents the security boundaries: no TLS, trusted output
parent directories, raw downloaded content, and explicit time/size limits.
