#include "WatchdogBoard.h"
#include "MPC5xxxSPIService.h"

#include <cstdint>

using namespace MPC5xxx;

namespace
{
	constexpr MPC5xxxSPIServiceConfiguration Configuration = {
		1U, 500000U, 16U,
		SPIClockPolarity::IdleLow,
		SPIClockPhase::CaptureOnTrailingEdge,
		500U, 438U, 2000U, false, false,
	};
	MPC5xxxSPIService* spi;
	std::uint16_t commandBase;
	std::uint8_t probeResponse[2];
	std::uint8_t firstServiceWord[2];
	std::uint8_t secondServiceWord[2];
	bool feedPending;

	constexpr std::uint16_t Command(std::uint16_t base, bool state)
	{
		const std::uint16_t word = base | static_cast<std::uint16_t>(state);
		std::uint16_t parity = word;
		parity ^= parity >> 8U;
		parity ^= parity >> 4U;
		parity ^= parity >> 2U;
		parity ^= parity >> 1U;
		return word | ((~parity & 1U) << 11U);
	}

	static_assert(Command(0xD400U, true) == 0xD401U);
	static_assert(Command(0xD400U, false) == 0xDC00U);
	static_assert(Command(0xD600U, true) == 0xDE01U);
	static_assert(Command(0xD600U, false) == 0xD600U);

	void EncodeWord(std::uint16_t word, std::uint8_t (&bytes)[2])
	{
		bytes[0] = static_cast<std::uint8_t>(word >> 8U);
		bytes[1] = static_cast<std::uint8_t>(word);
	}
}

void InitializeExternalWatchdog()
{
	SIU.PCR[93U].R = 0x0604U; // SCKA
	SIU.PCR[94U].R = 0x0504U; // SINA
	SIU.PCR[95U].R = 0x0604U; // SOUTA
	SIU.PCR[97U].R = 0x0604U; // PCSA1

	static MPC5xxxSPIService service(&DSPI_A, Configuration, 0U, 0U);
	spi = &service;

	static constexpr std::uint8_t probe[] = {0U, 0U};
	spi->Transfer(probe, probeResponse, sizeof(probe), []() {
		commandBase = (probeResponse[0] & 0x80U) != 0U ? 0xD600U : 0xD400U;
	});
}

void PollExternalWatchdog()
{
	MPC5xxxSPIService::Service(&DSPI_A);
}

void FeedExternalWatchdog()
{
	if (commandBase == 0U || feedPending || !spi->Ready())
		return;

	EncodeWord(Command(commandBase, true), firstServiceWord);
	EncodeWord(Command(commandBase, false), secondServiceWord);
	// Keep the words in separate transactions so PCS1 deasserts between them.
	feedPending = spi->Transfer(firstServiceWord, nullptr, sizeof(firstServiceWord), []() {
		feedPending = spi->Transfer(secondServiceWord, nullptr, sizeof(secondServiceWord), []() {
			feedPending = false;
		});
	});
}
