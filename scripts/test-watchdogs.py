#!/usr/bin/env python3
"""Exercise watchdog wire sequences on the host with fake SPI peripherals."""
import os
from pathlib import Path
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[1]

E39_PERIPHERAL = r'''
#pragma once
#include <cstdint>
#include <vector>
inline std::vector<std::uint32_t> transmitted, clears;
inline std::uint32_t response, polls, delay;
inline bool timeout;
struct Register {
    int kind;
    std::uint32_t value = 0;
    void operator=(std::uint32_t word) {
        value = word;
        if (kind == 0) { clears.push_back(word); polls = 0; }
        if (kind == 1) transmitted.push_back(word);
    }
    operator std::uint32_t() const {
        if (kind == 0) { ++polls; return !timeout && polls > delay ? 0x20000U : 0U; }
        if (kind == 2) return response;
        return value;
    }
};
struct PeripheralRegister { Register R; };
struct Peripheral {
    PeripheralRegister SR{{0}}, PUSHR{{1}}, POPR{{2}}, RSER{{3}};
};
inline Peripheral DSPI_A;
'''

E39_TEST = r'''
#include "WatchdogE39.cpp"
#include <cassert>
int main() {
    for (bool high : {false, true}) {
        transmitted.clear(); clears.clear();
        response = high ? 0x8000U : 0U;
        delay = 3; timeout = false;
        DSPI_A.RSER.R.value = 0xFFFFFFFFU;
        InitializeExternalWatchdog();
        assert(DSPI_A.RSER.R.value == 0U);
        assert(transmitted == std::vector<std::uint32_t>{0x10020000U});
        FeedExternalWatchdog();
        FeedExternalWatchdog();
        const std::uint32_t first = high ? 0x1002DE01U : 0x1002D401U;
        const std::uint32_t second = high ? 0x1002D600U : 0x1002DC00U;
        assert((transmitted == std::vector<std::uint32_t>{
            0x10020000U, first, second, first, second}));
        assert((clears == std::vector<std::uint32_t>{
            0xFFFF0000U, 0x20000U, 0x20000U, 0x20000U, 0x20000U, 0x20000U}));
    }
    // The reference kernel bounds its polling even if no response arrives.
    timeout = true;
    FeedExternalWatchdog();
    assert(polls == 0x8000U);
    assert(transmitted.size() == 7U);
}
'''

E78_TEST = r'''
#include "ON20845-007Device.h"
#include <array>
#include <cassert>
using namespace EmbeddedIOServices;
struct SPI : ISPIService {
    bool ready = true, accept = true;
    unsigned calls = 0;
    std::array<std::uint8_t, 6> sent{};
    const std::uint8_t* live = nullptr;
    spi_transfer_callback_t done;
    bool Ready() override { return ready; }
    bool Transfer(const std::uint8_t* tx, std::uint8_t* rx, std::size_t size,
                  spi_transfer_callback_t callback) override {
        ++calls;
        assert(rx == nullptr && size == 6U);
        if (!accept) return false;
        live = tx;
        for (unsigned i = 0; i < 6U; ++i) sent[i] = tx[i];
        done = callback;
        return true;
    }
};
int main() {
    SPI spi;
    E78::ON20845_007Device device(spi);
    spi.ready = false;
    device.ServiceWatchdog();
    assert(spi.calls == 0U);
    spi.ready = true; spi.accept = false;
    device.ServiceWatchdog(); // A rejected enqueue must not advance phase.
    spi.accept = true;
    device.ServiceWatchdog();
    const std::array<std::uint8_t, 6> first{0x54, 0x2C, 0, 0, 0, 0};
    const std::array<std::uint8_t, 6> second{0x6A, 0x2C, 0, 0, 0, 0};
    assert(spi.sent == first && spi.calls == 2U);
    device.ServiceWatchdog(); // Pending buffer must stay unchanged.
    assert(spi.calls == 2U);
    for (unsigned i = 0; i < 6U; ++i) assert(spi.live[i] == first[i]);
    spi.done();
    device.ServiceWatchdog();
    assert(spi.sent == second);
    spi.done();
    device.ServiceWatchdog();
    assert(spi.sent == first);
}
'''


def main():
    with tempfile.TemporaryDirectory(prefix="mpc5566-watchdogs-") as directory:
        directory = Path(directory)
        (directory / "MPC5xxx.h").write_text(E39_PERIPHERAL)
        for name, source, extra in (
            ("E39", E39_TEST, []),
            ("E78", E78_TEST, [ROOT / "src/ON20845-007Device.cpp"]),
        ):
            test = directory / f"test-{name}.cpp"
            test.write_text(source)
            binary = directory / name
            subprocess.run([
                os.environ.get("CXX", "c++"), "-std=c++17", "-Wall", "-Wextra", "-Werror",
                f"-I{directory}", f"-I{ROOT / 'include'}", f"-I{ROOT / 'src'}",
                f"-I{ROOT / 'libs/EmbeddedIOServices/include'}",
                str(test), *map(str, extra), "-o", str(binary),
            ], check=True)
            subprocess.run([str(binary)], check=True, timeout=10)
            print(f"{name}: watchdog sequence and transfer behavior verified")


if __name__ == "__main__":
    main()
