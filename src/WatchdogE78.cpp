#include "WatchdogBoard.h"
#include "MPC5xxxSPIService.h"
#include "ON20845-007Device.h"

using namespace MPC5xxx;

namespace
{
	constexpr MPC5xxxSPIServiceConfiguration Configuration = {
		0U, 4800000U, 16U,
		SPIClockPolarity::IdleLow,
		SPIClockPhase::CaptureOnLeadingEdge,
		500U, 1500U, 3000U, false, false,
	};
	E78::ON20845_007Device* watchdog;
}

void InitializeExternalWatchdog()
{
	SIU.PCR[98U].R = 0x0A04U;  // SCKD
	SIU.PCR[99U].R = 0x0914U;  // SIND
	SIU.PCR[100U].R = 0x0A14U; // SOUTD
	SIU.PCR[106U].R = 0x0A04U; // PCSD0

	static MPC5xxxSPIService spi(&DSPI_D, Configuration, 0U, 0U);
	static E78::ON20845_007Device device(spi);
	watchdog = &device;
}

void PollExternalWatchdog()
{
	MPC5xxxSPIService::Service(&DSPI_D);
}

void FeedExternalWatchdog()
{
	watchdog->ServiceWatchdog();
}
