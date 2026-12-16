#include "MPC55xxSystemClockService.h"
#include "MPC5xxxFlexCAN2Service.h"
#include "MPC5566FlashService.h"
#include "Watchdog.h"
#include "UDSService.h"

#include <cstddef>
#include <cstdint>

using namespace EmbeddedIOServices;
using namespace MPC5xxx;

#if defined(ECU_E39)
namespace
{
	constexpr E78::UDSMemoryRegion ShadowRegion = {0x00FFFC00U, 0x00000400U, true};

	void EnableFlashInterlockStores()
	{
		constexpr std::uint32_t flashEnd = 0x00300000U;
		constexpr std::uint32_t pageMask = 0xFFFFF000U;
		for (std::uint32_t index = 0U; index < 32U; ++index)
		{
			const std::uint32_t mas0 = 0x10000000U | (index << 16U);
			std::uint32_t mas1, mas2, mas3;
			asm volatile("mtspr 624, %3\n\tisync\n\ttlbre\n\tmfspr %0, 625\n\tmfspr %1, 626\n\tmfspr %2, 627"
				: "=r"(mas1), "=r"(mas2), "=r"(mas3) : "r"(mas0) : "memory");
			const auto sizeCode = (mas1 >> 8U) & 0xFU;
			const auto base = mas2 & pageMask;
			if ((mas1 & 0x80000000U) == 0U || sizeCode < 1U || sizeCode > 5U ||
				base >= flashEnd || base != (mas3 & pageMask) ||
				(1024U << (2U * sizeCode)) > flashEnd - base)
				continue;

			// The stock loader protects main flash against CPU stores. Flash
			// interlock writes need supervisor write access in the same mapping.
			asm volatile("mtspr 627, %0\n\ttlbwe\n\tisync"
				: : "r"(mas3 | 0x4U) : "memory");
		}
	}

	bool MapShadowPage()
	{
		constexpr std::uint32_t page = ShadowRegion.Address & ~0xFFFU;
		constexpr std::uint32_t valid = 0x80000000U;
		std::uint32_t mas1;
		// Search the bootloader's global data address space before adding a map.
		asm volatile("mtspr 630, %1\n\tisync\n\ttlbsx 0, %2\n\tmfspr %0, 625"
			: "=r"(mas1) : "r"(0U), "r"(page) : "memory");
		if ((mas1 & valid) != 0U)
			return true;

		for (std::uint32_t index = 0U; index < 32U; ++index)
		{
			const std::uint32_t mas0 = 0x10000000U | (index << 16U);
			asm volatile("mtspr 624, %1\n\tisync\n\ttlbre\n\tmfspr %0, 625"
				: "=r"(mas1) : "r"(mas0) : "memory");
			if ((mas1 & valid) != 0U)
				continue;

			// Identity-map one 4 KiB page as cache-inhibited, supervisor-read-only.
			asm volatile("mtspr 624, %0\n\tmtspr 625, %1\n\tmtspr 626, %2\n\tmtspr 627, %3\n\ttlbwe\n\tisync"
				: : "r"(mas0), "r"(valid | 0x100U), "r"(page | 0x8U), "r"(page | 0x1U) : "memory");
			return true;
		}
		return false;
	}
}
#endif

extern "C" [[noreturn]] void ExitToBootloaderUploadRoutine();

extern "C" int main()
{
	asm("wrteei 0");

#if defined(ECU_E39)
	constexpr std::uint32_t crystalHz = 16000000U;
#else
	constexpr std::uint32_t crystalHz = 8000000U;
#endif
	MPC55xxSystemClockService::Initialize(crystalHz, 128000000U);

	// BAM disables FlexCAN and returns these pads to GPIO before handoff.
	// Own the CAN-A routing rather than inheriting it from the stock loader.
	SIU.PCR[83U].R = 0x060CU; // CNTXA: primary function, push-pull output.
	SIU.PCR[84U].R = 0x0500U; // CNRXA: primary function, input enabled.

	InitializeWatchdog();

	MPC5xxxFlexCAN2Service::Initialize(CAN_A, CANBaudRate::Kbps500, 0U);
	ICommunicationService* const isotp = MPC5xxxFlexCAN2Service::Instance().GetISOTPService(
		{0x7E0U, 0U},
		{0x7E8U, 0U});
#if defined(ECU_E39)
	EnableFlashInterlockStores();
	if (!MapShadowPage())
		return 1;
	const E78::UDSMemoryRegion udsReadRegions[] = {
		{0x00000000U, 0x00000400U, true},
		{0x00000440U, 0x002FFBC0U, true},
		ShadowRegion,
		{0x40000000U, 0x00020000U, false},
	};
#else
	const E78::UDSMemoryRegion udsReadRegions[] = {
		{0x00000000U, 0x00003FE0U, true},
		{0x00004000U, 0x0001BFE0U, true},
		{0x00020000U, 0x002E0000U, true},
		{0x00FFFC00U, 0x00000400U, true},
		{0x40000000U, 0x00020000U, false},
	};
#endif
	const E78::UDSMemoryRegion udsWriteRegions[] = {
		{0x00000000U, 0x00300000U, true},
		{0x40000000U, 0x00020000U, false},
	};
	constexpr std::size_t readRegionCount = sizeof(udsReadRegions) / sizeof(udsReadRegions[0]);
	E78::MPC5566FlashService flashService(udsReadRegions, readRegionCount);
	E78::UDSService uds(
		*isotp,
		udsReadRegions,
		readRegionCount,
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
	bool resetAcknowledged = false;
	uds.SetResetHandler([&] {
		if (!flashService.Ready() || !isotp->Ready()) return false;
		const CANData_t reply{{2U, 0x51U, 0x03U}};
		MPC5xxxFlexCAN2Service::Instance().Send(
			{0x7E8U, 0U}, reply, 3U, [&] { resetAcknowledged = true; });
		return true;
	});

	const uint8_t readyResponse[] = {0x99};
	if (isotp->Ready())
		isotp->Send(readyResponse, 1U);

	while (true)
	{
		MPC5xxxFlexCAN2Service::PollFlexCAN(CAN_A);
		if (resetAcknowledged)
		{
			asm volatile("sync" ::: "memory");
			*reinterpret_cast<volatile std::uint32_t*>(0xc3f90010U) = 0x80000000U;
			asm volatile("sync" ::: "memory");
			for (;;) asm volatile("" ::: "memory");
		}
		FeedWatchdog();

		std::uint32_t now;
		asm volatile("mftb %0" : "=r"(now));
		if (isotp->Ready())
			flashService.Service(now);
	}
}
