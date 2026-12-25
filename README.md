# itch-feed-handler

Reads Nasdaq TotalView-ITCH 5.0 data from a file, rebuilds the order book for
many symbols, and publishes top-of-book updates to a second thread through a
lock-free queue. Windows only, built with MSVC.

Work in progress. The full design, limits, results and reproduction steps will
be added in the last milestone.

## Specifications

The PDFs are not stored in this repository. Download them into `docs/`:

- Nasdaq TotalView-ITCH 5.0:
  https://www.nasdaqtrader.com/content/technicalsupport/specifications/dataproducts/NQTVITCHspecification.pdf
- BinaryFILE 1.0 (the file framing used by the sample data):
  https://www.nasdaqtrader.com/content/technicalsupport/specifications/dataproducts/binaryfile.pdf

## Build

Run from a "x64 Native Tools Command Prompt for VS 2022":

    cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
    cmake --build build
    ctest --test-dir build --output-on-failure

AddressSanitizer build:

    cmake -S . -B build-asan -G Ninja -DCMAKE_BUILD_TYPE=Debug -DITCH_ASAN=ON
    cmake --build build-asan
    ctest --test-dir build-asan --output-on-failure

## Benchmark CPUs

The two benchmark threads default to logical CPUs 2 and 4. Override them with
the environment variables `ITCH_PRODUCER_CPU` and `ITCH_CONSUMER_CPU`. Run
`build\itch_sysinfo.exe` to see which CPUs are the first thread of a P-core.
