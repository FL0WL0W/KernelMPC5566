#include "WatchdogBoard.h"
#include "MPC5xxx.h"

#include <cstdint>

namespace
{
	std::uint16_t commandBase;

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

	std::uint16_t Transfer(std::uint16_t word)
	{
		// Match Kernel-E39.bin offset 0xE88: CTAR1, PCS1, CONT=0.
		DSPI_A.SR.R = 0x00020000U; // Clear RFDF before starting.
		DSPI_A.PUSHR.R = 0x10020000U | word;
		for (std::uint32_t count = 0U; count < 0x8000U; ++count)
		{
			if ((DSPI_A.SR.R & 0x00020000U) != 0U)
				break;
		}
		return static_cast<std::uint16_t>(DSPI_A.POPR.R);
	}
}

void InitializeExternalWatchdog()
{
	// E39/E39A uses the bootloader's DSPI-A MCR, CTAR1 and pad routing.
	// These are deliberately preserved, as in the downloaded E39 kernel.
	DSPI_A.SR.R = 0xFFFF0000U;
	DSPI_A.RSER.R = 0U;
	commandBase = (Transfer(0U) & 0x8000U) != 0U ? 0xD600U : 0xD400U;
}

void PollExternalWatchdog()
{
	// Transfers complete synchronously in FeedExternalWatchdog.
}

void FeedExternalWatchdog()
{
	Transfer(Command(commandBase, true));
	Transfer(Command(commandBase, false));
}
