#include "MPC55xxSystemClockService.h"
#include "MPC5xxxFlexCAN2Service.h"
#include "MPC5566FlashService.h"
#include "Watchdog.h"
#include "UDSService.h"

#include <cstddef>
#include <cstdint>

using namespace EmbeddedIOServices;
using namespace MPC5xxx;

extern "C" [[noreturn]] void ExitToBootloaderUploadRoutine();

extern "C" int main()
{
	asm("wrteei 0");

	MPC55xxSystemClockService::Initialize(8000000U, 128000000U);

	// BAM disables FlexCAN and returns these pads to GPIO before handoff.
	// Own the CAN-A routing rather than inheriting it from the stock loader.
	SIU.PCR[83U].R = 0x060CU; // CNTXA: primary function, push-pull output.
	SIU.PCR[84U].R = 0x0500U; // CNRXA: primary function, input enabled.

	InitializeWatchdog();

	MPC5xxxFlexCAN2Service::Initialize(CAN_A, CANBaudRate::Kbps500, 0U);
	ICommunicationService* const isotp = MPC5xxxFlexCAN2Service::Instance().GetISOTPService(
		{0x7E0U, 0U},
		{0x7E8U, 0U});
	const E78::UDSMemoryRegion udsReadRegions[] = {
		{0x00000000U, 0x00003FE0U, true},
		{0x00004000U, 0x0001BFE0U, true},
		{0x00020000U, 0x002E0000U, true},
		{0x00FFFC00U, 0x00000400U, true},
		{0x40000000U, 0x00020000U, false},
	};
	const E78::UDSMemoryRegion udsWriteRegions[] = {
		{0x00000000U, 0x00300000U, true},
		{0x40000000U, 0x00020000U, false},
	};
	E78::MPC5566FlashService flashService;
	E78::UDSService uds(
		*isotp,
		udsReadRegions,
		sizeof(udsReadRegions) / sizeof(udsReadRegions[0]),
		udsWriteRegions,
		sizeof(udsWriteRegions) / sizeof(udsWriteRegions[0]),
		[&flashService](std::uint32_t address,
			const std::uint8_t* data,
			std::size_t length,
			E78::UDSFlashWriteCompletion completion) {
			return flashService.QueueWrite(address, data, length, completion);
		},
		ExitToBootloaderUploadRoutine,
		[&flashService](std::uint8_t subFunction,
			std::uint16_t routineIdentifier,
			const std::uint8_t* optionRecord,
			std::size_t optionRecordLength,
			ICommunicationService *sendService) {
			return flashService.HandleRoutineControl(
				subFunction,
				routineIdentifier,
				optionRecord,
				optionRecordLength,
				sendService);
		});
	(void)uds;

	const uint8_t readyResponse[] = {0x99};
	if (isotp->Ready())
		isotp->Send(readyResponse, 1U);

	while (true)
	{
		MPC5xxxFlexCAN2Service::PollFlexCAN(CAN_A);
		FeedWatchdog();

		std::uint32_t now;
		asm volatile("mftb %0" : "=r"(now));
		if (isotp->Ready())
			flashService.Service(now);
	}
}
