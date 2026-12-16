#include "UDSService.h"

#include "LZ4.h"

namespace E78
{
	UDSService::UDSService(
		EmbeddedIOServices::ICommunicationService& communication,
		const UDSMemoryRegion* readRegions,
		std::size_t readRegionCount,
		const UDSMemoryRegion* writeRegions,
		std::size_t writeRegionCount,
		UDSFlashWriteFunction writeFlash,
		UDSExitToBootloaderFunction exitToBootloader,
		UDSRoutineControlFunction routineControl)
		: _communication(communication),
		  _readRegions(readRegions),
		  _readRegionCount(readRegionCount),
		  _writeRegions(writeRegions),
		  _writeRegionCount(writeRegionCount),
		  _writeFlash(writeFlash),
		  _exitToBootloader(exitToBootloader),
		  _routineControl(routineControl),
		  _callbackId(_communication.RegisterReceiveCallBack(
			  [this](EmbeddedIOServices::ICommunicationService *sendService,
				  const void* data,
				  std::size_t length) {
				  return HandleRequest(sendService, data, length);
			  }))
	{
	}

	UDSService::~UDSService()
	{
		_communication.UnRegisterReceiveCallBack(_callbackId);
	}

	const UDSMemoryRegion* UDSService::FindRegion(
		const UDSMemoryRegion* regions,
		std::size_t regionCount,
		std::uint32_t address,
		std::uint32_t length) const
	{
		if (regions == nullptr || length == 0U)
			return nullptr;
		const std::uint32_t end = address + length - 1U;
		if (end < address)
			return nullptr;
		for (std::size_t i = 0U; i < regionCount; ++i)
		{
			const UDSMemoryRegion& region = regions[i];
			if (region.Length == 0U)
				continue;
			const std::uint32_t regionEnd =
				region.Address + region.Length - 1U;
			if (regionEnd >= region.Address &&
				address >= region.Address && end <= regionEnd)
				return &region;
		}
		return nullptr;
	}

	std::uint8_t UDSService::ReadByteOrFF(std::uint64_t address) const
	{
		if (address > 0xFFFFFFFFULL)
			return 0xFFU;
		const std::uint32_t physicalAddress =
			static_cast<std::uint32_t>(address);
		if (FindRegion(
				_readRegions,
				_readRegionCount,
				physicalAddress,
				1U) == nullptr)
		{
			return 0xFFU;
		}
		return *reinterpret_cast<const volatile std::uint8_t*>(
			physicalAddress);
	}

	bool UDSService::WriteMemory(
		std::uint32_t address,
		const std::uint8_t* data,
		std::size_t length,
		UDSFlashWriteCompletion completion)
	{
		const UDSMemoryRegion* const region = FindRegion(
			_writeRegions,
			_writeRegionCount,
			address,
			static_cast<std::uint32_t>(length));
		if (region == nullptr)
			return false;
		if (region->RequiresFlashWriter)
			return _writeFlash && _writeFlash(address, data, length, completion);

		volatile std::uint8_t* const destination =
			reinterpret_cast<volatile std::uint8_t*>(address);
		for (std::size_t i = 0U; i < length; ++i)
			destination[i] = data[i];
		completion(true);
		return true;
	}

	void UDSService::SendNegative(
		EmbeddedIOServices::ICommunicationService *sendService,
		std::uint8_t service,
		std::uint8_t code) const
	{
		const std::uint8_t response[] = {0x7FU, service, code};
		sendService->Send(response, sizeof(response));
	}

	std::size_t UDSService::HandleReadMemory(
		EmbeddedIOServices::ICommunicationService *sendService,
		const std::uint8_t* data,
		std::size_t length)
	{
		if (length < 3U)
		{
			SendNegative(sendService, 0x23U, 0x13U);
			return length;
		}
		const std::uint8_t addressLength = data[0] & 0x0FU;
		const std::uint8_t sizeLength = data[0] >> 4U;
		if (addressLength == 0U || addressLength > 4U ||
			sizeLength == 0U || sizeLength > 4U ||
			length != 1U + addressLength + sizeLength)
		{
			SendNegative(sendService, 0x23U, 0x13U);
			return length;
		}
		std::uint32_t address = 0U;
		for (std::uint8_t i = 0U; i < addressLength; ++i)
			address = (address << 8U) | data[1U + i];
		std::uint32_t readLength = 0U;
		for (std::uint8_t i = 0U; i < sizeLength; ++i)
			readLength = (readLength << 8U) |
				data[1U + addressLength + i];
		if (readLength == 0U || readLength > MaximumMessageLength - 1U)
		{
			SendNegative(sendService, 0x23U, 0x31U);
			return length;
		}
		_response[0] = 0x63U;
		for (std::uint32_t i = 0U; i < readLength; ++i)
		{
			_response[1U + i] = ReadByteOrFF(
				static_cast<std::uint64_t>(address) + i);
		}
		sendService->Send(_response, 1U + readLength);
		return length;
	}

	std::size_t UDSService::HandleRequestTransfer(
		EmbeddedIOServices::ICommunicationService *sendService,
		const std::uint8_t* data,
		std::size_t length,
		bool upload)
	{
		const std::uint8_t service = upload ? 0x35U : 0x34U;
		if (length < 4U)
		{
			SendNegative(sendService, service, 0x13U);
			return length;
		}
		const std::uint8_t format = data[0];
		const std::uint8_t addressLength = data[1] & 0x0FU;
		const std::uint8_t sizeLength = data[1] >> 4U;
		if (addressLength == 0U || addressLength > 4U ||
			sizeLength == 0U || sizeLength > 4U ||
			length != 2U + addressLength + sizeLength)
		{
			SendNegative(sendService, service, 0x13U);
			return length;
		}
		if (format != 0U && format != LZ4DataFormatIdentifier)
		{
			SendNegative(sendService, service, 0x31U);
			return length;
		}
		std::uint32_t address = 0U;
		for (std::uint8_t i = 0U; i < addressLength; ++i)
			address = (address << 8U) | data[2U + i];
		std::uint32_t size = 0U;
		for (std::uint8_t i = 0U; i < sizeLength; ++i)
			size = (size << 8U) | data[2U + addressLength + i];
		const UDSMemoryRegion* const region = upload
			? nullptr
			: FindRegion(_writeRegions, _writeRegionCount, address, size);
		if (size == 0U || (!upload && region == nullptr))
		{
			SendNegative(sendService, service, 0x31U);
			return length;
		}
		if (!upload && region->RequiresFlashWriter &&
			((address & 7U) != 0U || (size & 7U) != 0U))
		{
			SendNegative(sendService, service, 0x31U);
			return length;
		}

		TransferState& state = upload ? _upload : _download;
		state.Address = address;
		state.Size = size;
		state.BytesTransferred = 0U;
		state.DataFormatIdentifier = format;
		state.NextBlockSequenceCounter = 1U;
		state.PreviousBlockSequenceCounter = 0U;
		state.PreviousBlockValid = false;
		state.PreviousBlockComplete = false;
		state.PreviousBlockSuccessful = false;
		state.Active = true;
		(upload ? _download : _upload).Active = false;
		_previousUploadResponseLength = 0U;
		if (!upload)
		{
			_pendingDownloadWrites = 0U;
			_downloadFailed = false;
		}

		const std::uint8_t response[] = {
			static_cast<std::uint8_t>(upload ? 0x75U : 0x74U),
			0x20U,
			static_cast<std::uint8_t>(
				(upload ? MaximumMessageLength : MaximumDownloadMessageLength) >> 8U),
			static_cast<std::uint8_t>(
				upload ? MaximumMessageLength : MaximumDownloadMessageLength),
		};
		sendService->Send(response, sizeof(response));
		return length;
	}

	std::size_t UDSService::HandleUploadData(
		EmbeddedIOServices::ICommunicationService *sendService,
		const std::uint8_t* data,
		std::size_t length)
	{
		if (length != 1U)
		{
			SendNegative(sendService, 0x36U, 0x13U);
			return length;
		}
		const std::uint8_t counter = data[0];
		if (_upload.PreviousBlockValid &&
			counter == _upload.PreviousBlockSequenceCounter)
		{
			sendService->Send(_response, _previousUploadResponseLength);
			return length;
		}
		if (counter != _upload.NextBlockSequenceCounter)
		{
			SendNegative(sendService, 0x36U, 0x73U);
			return length;
		}
		if (_upload.BytesTransferred >= _upload.Size)
		{
			SendNegative(sendService, 0x36U, 0x24U);
			return length;
		}

		const std::uint32_t remaining =
			_upload.Size - _upload.BytesTransferred;
		_response[0] = 0x76U;
		_response[1] = counter;
		std::uint32_t blockLength = 0U;
		if (_upload.DataFormatIdentifier == LZ4DataFormatIdentifier)
		{
			blockLength = remaining < MaximumLZ4BlockLength
				? remaining : MaximumLZ4BlockLength;
			for (std::uint32_t i = 0U; i < blockLength; ++i)
			{
				_lz4Buffer[i] = ReadByteOrFF(
					static_cast<std::uint64_t>(_upload.Address) +
					_upload.BytesTransferred + i);
			}
			std::size_t compressedLength;
			Kernel::LZ4EncodeResult result;
			do
			{
				compressedLength = MaximumMessageLength - 4U;
				result = Kernel::EncodeLZ4Block(
					_lz4Buffer,
					blockLength,
					_response + 4U,
					compressedLength);
				if (result == Kernel::LZ4EncodeResult::OutputTooSmall)
					blockLength /= 2U;
			} while (result == Kernel::LZ4EncodeResult::OutputTooSmall &&
				blockLength != 0U);
			if (result != Kernel::LZ4EncodeResult::Success)
			{
				_upload.Active = false;
				SendNegative(sendService, 0x36U, 0x72U);
				return length;
			}
			_response[2] = static_cast<std::uint8_t>(blockLength >> 8U);
			_response[3] = static_cast<std::uint8_t>(blockLength);
			_previousUploadResponseLength = static_cast<std::uint16_t>(
				4U + compressedLength);
		}
		else
		{
			const std::uint32_t maximumDataLength = MaximumMessageLength - 2U;
			blockLength = remaining < maximumDataLength
				? remaining : maximumDataLength;
			for (std::uint32_t i = 0U; i < blockLength; ++i)
			{
				_response[2U + i] = ReadByteOrFF(
					static_cast<std::uint64_t>(_upload.Address) +
					_upload.BytesTransferred + i);
			}
			_previousUploadResponseLength = static_cast<std::uint16_t>(
				2U + blockLength);
		}
		_upload.BytesTransferred += blockLength;
		_upload.PreviousBlockSequenceCounter = counter;
		_upload.PreviousBlockValid = true;
		_upload.NextBlockSequenceCounter = static_cast<std::uint8_t>(counter + 1U);
		sendService->Send(_response, _previousUploadResponseLength);
		return length;
	}

	std::size_t UDSService::HandleDownloadData(
		EmbeddedIOServices::ICommunicationService *sendService,
		const std::uint8_t* data,
		std::size_t length)
	{
		if (length < 2U || length > MaximumDownloadMessageLength - 1U)
		{
			SendNegative(sendService, 0x36U, 0x13U);
			return length;
		}
		const std::uint8_t counter = data[0];
		if (_download.PreviousBlockValid &&
			counter == _download.PreviousBlockSequenceCounter)
		{
			const std::uint8_t response[] = {0x76U, counter};
			sendService->Send(response, sizeof(response));
			return length;
		}
		if (counter != _download.NextBlockSequenceCounter)
		{
			SendNegative(sendService, 0x36U, 0x73U);
			return length;
		}
		if (_download.BytesTransferred >= _download.Size)
		{
			SendNegative(sendService, 0x36U, 0x24U);
			return length;
		}

		const bool compressed =
			_download.DataFormatIdentifier == LZ4DataFormatIdentifier;
		if (compressed && length < 4U)
		{
			SendNegative(sendService, 0x36U, 0x13U);
			return length;
		}
		std::uint32_t blockLength = static_cast<std::uint32_t>(length - 1U);
		const std::uint8_t* blockData = data + 1U;
		if (compressed)
		{
			blockLength = (static_cast<std::uint32_t>(data[1]) << 8U) | data[2];
			if (blockLength == 0U || blockLength > MaximumLZ4BlockLength)
			{
				SendNegative(sendService, 0x36U, 0x31U);
				return length;
			}
			if (Kernel::DecodeLZ4Block(
					data + 3U,
					length - 3U,
					_lz4Buffer,
					blockLength) != Kernel::LZ4DecodeResult::Success)
			{
				SendNegative(sendService, 0x36U, 0x72U);
				return length;
			}
			blockData = _lz4Buffer;
		}
		if (blockLength > _download.Size - _download.BytesTransferred)
		{
			_download.Active = false;
			SendNegative(sendService, 0x36U, 0x71U);
			return length;
		}
		const std::uint32_t address =
			_download.Address + _download.BytesTransferred;
		const UDSMemoryRegion* const writeRegion = FindRegion(
			_writeRegions,
			_writeRegionCount,
			address,
			blockLength);
		if (writeRegion != nullptr && writeRegion->RequiresFlashWriter &&
			(blockLength & 7U) != 0U)
		{
			SendNegative(sendService, 0x36U, 0x31U);
			return length;
		}
		const std::uint32_t previousBytesTransferred =
			_download.BytesTransferred;
		const std::uint8_t previousSequenceCounter =
			_download.PreviousBlockSequenceCounter;
		const bool previousBlockValid = _download.PreviousBlockValid;
		const bool previousBlockComplete = _download.PreviousBlockComplete;
		const bool previousBlockSuccessful = _download.PreviousBlockSuccessful;
		_download.BytesTransferred += blockLength;
		_download.PreviousBlockSequenceCounter = counter;
		_download.PreviousBlockValid = true;
		_download.PreviousBlockComplete = false;
		_download.PreviousBlockSuccessful = false;
		_download.NextBlockSequenceCounter = static_cast<std::uint8_t>(counter + 1U);
		++_pendingDownloadWrites;
		const bool queued = WriteMemory(
			address,
			blockData,
			blockLength,
			[this, counter](bool successful) {
				if (_pendingDownloadWrites != 0U)
					--_pendingDownloadWrites;
				if (counter == _download.PreviousBlockSequenceCounter)
				{
					_download.PreviousBlockComplete = true;
					_download.PreviousBlockSuccessful = successful;
				}
				if (!successful)
					_downloadFailed = true;
			});
		if (!queued)
		{
			--_pendingDownloadWrites;
			_download.BytesTransferred = previousBytesTransferred;
			_download.PreviousBlockSequenceCounter = previousSequenceCounter;
			_download.PreviousBlockValid = previousBlockValid;
			_download.PreviousBlockComplete = previousBlockComplete;
			_download.PreviousBlockSuccessful = previousBlockSuccessful;
			_download.NextBlockSequenceCounter = counter;
			// The flash writer owns one active and one waiting buffer. Keep the
			// transfer alive so the client can retry if both are occupied.
			SendNegative(sendService, 0x36U, 0x21U);
			return length;
		}
		const std::uint8_t response[] = {0x76U, counter};
		sendService->Send(response, sizeof(response));
		return length;
	}

	std::size_t UDSService::HandleTransferData(
		EmbeddedIOServices::ICommunicationService *sendService,
		const std::uint8_t* data,
		std::size_t length)
	{
		if (_upload.Active)
			return HandleUploadData(sendService, data, length);
		if (_download.Active)
			return HandleDownloadData(sendService, data, length);
		SendNegative(sendService, 0x36U, 0x24U);
		return length;
	}

	std::size_t UDSService::HandleTransferExit(
		EmbeddedIOServices::ICommunicationService *sendService,
		std::size_t length)
	{
		if (length != 0U)
		{
			SendNegative(sendService, 0x37U, 0x13U);
			return length;
		}
		const bool complete =
			(_download.Active &&
			 _download.BytesTransferred == _download.Size) ||
			(_upload.Active && _upload.BytesTransferred == _upload.Size);
		if (!complete)
		{
			SendNegative(sendService, 0x37U, 0x24U);
			return length;
		}
		if (_download.Active && _pendingDownloadWrites != 0U)
		{
			SendNegative(sendService, 0x37U, 0x21U);
			return length;
		}
		if (_download.Active && _downloadFailed)
		{
			_download.Active = false;
			SendNegative(sendService, 0x37U, 0x72U);
			return length;
		}
		_download.Active = false;
		_upload.Active = false;
		const std::uint8_t response[] = {0x77U};
		sendService->Send(response, sizeof(response));
		return length;
	}

	std::size_t UDSService::HandleRoutineControl(
		EmbeddedIOServices::ICommunicationService *sendService,
		const std::uint8_t* data,
		std::size_t length)
	{
		if (length < 3U)
		{
			SendNegative(sendService, 0x31U, 0x13U);
			return length;
		}
		const std::uint8_t subFunction = data[0] & 0x7FU;
		const std::uint16_t routineIdentifier =
			(static_cast<std::uint16_t>(data[1]) << 8U) | data[2];
		if (!_routineControl || !_routineControl(
				subFunction,
				routineIdentifier,
				data + 3U,
				length - 3U,
				sendService))
			SendNegative(sendService, 0x31U, 0x31U);
		return length;
	}

	std::size_t UDSService::HandleRequest(
		EmbeddedIOServices::ICommunicationService *sendService,
		const void* data,
		std::size_t length)
	{
		if (data == nullptr || length == 0U)
			return 0U;
		const std::uint8_t* const request =
			static_cast<const std::uint8_t*>(data);
		if (_resetPending) return length;
		switch (request[0])
		{
		case 0x10U:
			if (length != 2U)
			{
				SendNegative(sendService, 0x10U, 0x13U);
			}
			else if (request[1] != 0x02U)
			{
				SendNegative(sendService, 0x10U, 0x12U);
			}
			else if (!_exitToBootloader)
			{
				SendNegative(sendService, 0x10U, 0x22U);
			}
			else
			{
				// Match the application's successful programming-session response.
				const std::uint8_t response[] = {0x50U};
				sendService->Send(response, sizeof(response));
				_exitToBootloader();
			}
			break;
		case 0x11U:
			if (length != 2U)
				SendNegative(sendService, 0x11U, 0x13U);
			else if (request[1] != 0x03U)
				SendNegative(sendService, 0x11U, 0x12U);
			else if (!_requestReset)
				SendNegative(sendService, 0x11U, 0x22U);
			else if (_pendingDownloadWrites != 0U || !_requestReset())
				SendNegative(sendService, 0x11U, 0x21U);
			else
				_resetPending = true;
			break;
		case 0x22U:
		{
			if (length != 3U)
				SendNegative(sendService, 0x22U, 0x13U);
			else if (request[1] != 0xF1U || request[2] != 0xA0U)
				SendNegative(sendService, 0x22U, 0x31U);
			else
			{
				// Project DID F1A0 identifies a running programming kernel.
				const std::uint8_t response[] = {0x62U, 0xF1U, 0xA0U, 'M', 'P', 'K', 1U};
				sendService->Send(response, sizeof(response));
			}
			break;
		}
		case 0x23U:
			HandleReadMemory(sendService, request + 1U, length - 1U);
			break;
		case 0x34U:
			HandleRequestTransfer(sendService, request + 1U, length - 1U, false);
			break;
		case 0x35U:
			HandleRequestTransfer(sendService, request + 1U, length - 1U, true);
			break;
		case 0x36U:
			HandleTransferData(sendService, request + 1U, length - 1U);
			break;
		case 0x37U:
			HandleTransferExit(sendService, length - 1U);
			break;
		case 0x31U:
			HandleRoutineControl(sendService, request + 1U, length - 1U);
			break;
		case 0x27U:
			if (length >= 2U && request[1] == 0x01U)
			{
				const std::uint8_t response[] = {0x67U, 0x01U, 0x00U, 0x00U};
				sendService->Send(response, sizeof(response));
			}
			else
			{
				SendNegative(sendService, 0x27U, 0x12U);
			}
			break;
		default:
			SendNegative(sendService, request[0], 0x11U);
			break;
		}
		return length;
	}
}
