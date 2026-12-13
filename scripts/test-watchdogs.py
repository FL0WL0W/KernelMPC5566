#!/usr/bin/env python3
"""Exercise watchdog wire sequences on the host with fake SPI peripherals."""
import os
from pathlib import Path
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[1]

E39_SPI = r'''
#pragma once
#include <cassert>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <utility>
#include <vector>

namespace MPC5xxx {
enum class SPIClockPolarity { IdleLow };
enum class SPIClockPhase { CaptureOnTrailingEdge };
struct MPC5xxxSPIServiceConfiguration {
    unsigned chipSelect, speed, bits;
    SPIClockPolarity polarity;
    SPIClockPhase phase;
    unsigned setup, hold, delay;
    bool lsbFirst, activeHigh;
};
inline struct { struct { std::uint16_t R; } PCR[128]; } SIU;
inline int DSPI_A;
inline std::vector<std::uint16_t> transmitted;
inline std::uint8_t response;
inline std::uint8_t* receive;
inline std::function<void()> complete;
class MPC5xxxSPIService {
public:
    MPC5xxxSPIService(int* dspi, MPC5xxxSPIServiceConfiguration config,
                      unsigned priority, std::size_t stagingBufferSize) {
        assert(dspi == &DSPI_A && config.chipSelect == 1 && config.bits == 16 && !config.activeHigh);
        assert(config.speed == 500000 && priority == 0 && stagingBufferSize == 0);
    }
    bool Ready() { return true; }
    bool Transfer(const std::uint8_t* tx, std::uint8_t* rx, std::size_t size,
                  std::function<void()> callback) {
        assert(size == 2 && !complete);
        transmitted.push_back((tx[0] << 8) | tx[1]);
        receive = rx;
        complete = std::move(callback);
        return true;
    }
    static void Service(int* dspi) {
        assert(dspi == &DSPI_A);
        if (!complete) return;
        if (receive) receive[0] = response;
        auto callback = std::exchange(complete, {});
        callback();
    }
};
}
'''

E39_TEST = r'''
#include "WatchdogE39.cpp"
#include <cassert>
int main() {
    for (bool high : {false, true}) {
        transmitted.clear();
        commandBase = 0;
        response = high ? 0x80U : 0U;
        InitializeExternalWatchdog();
        assert(SIU.PCR[93].R == 0x0604U);
        assert(SIU.PCR[94].R == 0x0504U);
        assert(SIU.PCR[95].R == 0x0604U);
        assert(SIU.PCR[97].R == 0x0604U);
        FeedExternalWatchdog();
        assert((transmitted == std::vector<std::uint16_t>{0U}));
        PollExternalWatchdog();

        const std::uint16_t first = high ? 0xDE01U : 0xD401U;
        const std::uint16_t second = high ? 0xD600U : 0xDC00U;
        FeedExternalWatchdog();
        FeedExternalWatchdog();
        assert((transmitted == std::vector<std::uint16_t>{0U, first}));
        PollExternalWatchdog();
        FeedExternalWatchdog();
        assert((transmitted == std::vector<std::uint16_t>{0U, first, second}));
        PollExternalWatchdog();

        FeedExternalWatchdog();
        PollExternalWatchdog();
        PollExternalWatchdog();
        assert((transmitted == std::vector<std::uint16_t>{
            0U, first, second, first, second}));
    }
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
        (directory / "MPC5xxxSPIService.h").write_text(E39_SPI)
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
