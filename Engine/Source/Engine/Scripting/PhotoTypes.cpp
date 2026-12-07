#include "EnginePCH.h"
#include "Engine/Scripting/PhotoTypes.h"

#include "Engine/Scripting/ScriptLimits.h"

namespace Engine {

	std::string_view PhotoStatusToString(PhotoStatus status)
	{
		switch (status)
		{
			case PhotoStatus::Pending:     return "Pending";
			case PhotoStatus::Saved:       return "Saved";
			case PhotoStatus::Failed:      return "Failed";
			case PhotoStatus::Unavailable: return "Unavailable";
		}
		return "Unavailable";
	}

	bool IsValidPhotoName(std::string_view name)
	{
		if (name.empty() || name.size() > MaxPhotoNameBytes)
			return false;
		for (const char character : name)
		{
			const bool letter = (character >= 'a' && character <= 'z') || (character >= 'A' && character <= 'Z');
			const bool digit = character >= '0' && character <= '9';
			if (!letter && !digit && character != '_' && character != '-')
				return false;
		}
		return true;
	}

	Status ValidatePhotoName(std::string_view name)
	{
		if (IsValidPhotoName(name))
			return {};
		return MakeError(ErrorCode::InvalidArgument, "a photo's name is 1 to {} bytes of letters, digits, underscores and hyphens (got {} bytes)",
			MaxPhotoNameBytes, name.size());
	}

	Status CheckPhotoRequest(const PhotoRequest& request)
	{
		ENGINE_TRY(ValidatePhotoName(request.Name));
		const auto checkSide = [](std::string_view side, uint32_t value) -> Status
		{
			if (value != 0 && (value < MinPhotoDimension || value > MaxPhotoDimension))
				return MakeError(ErrorCode::InvalidArgument, "a photo's {} is {} to {} pixels (got {})", side, MinPhotoDimension, MaxPhotoDimension, value);
			return {};
		};
		ENGINE_TRY(checkSide("Width", request.Width));
		ENGINE_TRY(checkSide("Height", request.Height));
		return {};
	}

}
