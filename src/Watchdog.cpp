#include "Watchdog.h"
#include "WatchdogBoard.h"

#include <cstdint>

namespace
{
	constexpr std::uint32_t FeedPeriodTicks = 0x00061A80U;
	std::uint32_t lastFeed;

	std::uint32_t ReadTimebase()
	{
		std::uint32_t value;
		asm volatile("mftb %0" : "=r"(value));
		return value;
	}
}

void InitializeWatchdog()
{
	InitializeExternalWatchdog();
	lastFeed = ReadTimebase();
}

void FeedWatchdog()
{
	PollExternalWatchdog();
	const std::uint32_t now = ReadTimebase();
	if (static_cast<std::uint32_t>(now - lastFeed) < FeedPeriodTicks)
		return;
	lastFeed = now;

#if defined(ECU_E78)
	constexpr std::uint32_t coreService = 0x40000000U;
#elif defined(ECU_E39)
	constexpr std::uint32_t coreService = 0xC0000000U;
#else
#error Select an ECU watchdog implementation
#endif
	asm volatile("isync\n\tmtspr 336, %0\n\tisync"
		: : "r"(coreService) : "memory");
	FeedExternalWatchdog();
}
