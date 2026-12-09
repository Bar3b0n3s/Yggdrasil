#include "TestsPCH.h"
#include "Support/InMemoryAssetManager.h"

#include "Engine/Asset/BuiltinAssets.h"

#include <algorithm>
#include <format>
#include <span>
#include <utility>

namespace Engine {

	namespace Test {

		InMemoryAssetManager::InMemoryAssetManager()
			: m_Jobs(0, m_MainThreadQueue)
		{
		}

		InMemoryAssetManager::~InMemoryAssetManager() = default;

		void InMemoryAssetManager::Publish(AssetHandle handle, AssetRef<Asset> asset, std::string path)
		{
			m_Assets.insert_or_assign(handle, std::move(asset));
			m_Released.erase(handle);
			if (!path.empty())
				m_Paths.insert_or_assign(handle, std::move(path));
			BumpVersion(handle);
		}

		void InMemoryAssetManager::Remove(AssetHandle handle)
		{
			m_Assets.erase(handle);
			m_Paths.erase(handle);
			m_Released.erase(handle);
			BumpVersion(handle);
		}

		Status InMemoryAssetManager::Release(AssetHandle handle)
		{
			if (!handle.IsValid() || IsBuiltinAssetHandle(handle))
				return MakeError(ErrorCode::InvalidArgument, "asset {} is never released", handle);
			if (!m_Assets.contains(handle))
				return MakeError(ErrorCode::NotFound, "no asset {}", handle);
			if (const auto refused = m_RefusedReleases.find(handle); refused != m_RefusedReleases.end())
				return MakeError(refused->second, "asset {} is refused its release", handle);
			if (m_Held.contains(handle))
				return MakeError(ErrorCode::InvalidState, "asset {} is loading: a running load is never released", handle);
			if (m_Released.insert(handle).second)
			{
				++m_ReleaseCount;
				MarkReleased(handle);
			}
			return {};
		}

		void InMemoryAssetManager::HoldLoading(AssetHandle handle, bool held)
		{
			if (held)
				m_Held.insert(handle);
			else
				m_Held.erase(handle);
		}

		void InMemoryAssetManager::RefuseRelease(AssetHandle handle, std::optional<ErrorCode> code)
		{
			if (code.has_value())
				m_RefusedReleases.insert_or_assign(handle, *code);
			else
				m_RefusedReleases.erase(handle);
		}

		void InMemoryAssetManager::FailCookedHash(AssetHandle handle, ErrorCode code)
		{
			m_CookedHashFailures.insert_or_assign(handle, code);
		}

		Result<uint64_t> InMemoryAssetManager::GetCookedHash(AssetHandle handle)
		{
			if (const auto failure = m_CookedHashFailures.find(handle); failure != m_CookedHashFailures.end())
				return MakeError(failure->second, "asset {} cannot be hashed: its import failed", handle);
			return AssetManager::GetCookedHash(handle);
		}

		Result<AssetRef<Asset>> InMemoryAssetManager::Load(AssetHandle handle)
		{
			if (IsBuiltinAssetHandle(handle) && !m_Assets.contains(handle))
				return GetProceduralBuiltin(handle);
			const auto found = m_Assets.find(handle);
			if (found == m_Assets.end())
				return MakeError(ErrorCode::NotFound, "no asset {}", handle);
			// Like both production managers (AssetManager::NotifyLoaded): every successful load of a published asset; a released
			// one is loaded again at its version.
			m_Released.erase(handle);
			AssetRef<Asset> asset = found->second;
			NotifyLoaded(handle);
			return asset;
		}

		JobHandle<AssetRef<Asset>> InMemoryAssetManager::LoadAsync(AssetHandle handle)
		{
			return m_Jobs.Submit([result = Load(handle)]()
			{
				return result;
			});
		}

		AssetState InMemoryAssetManager::GetState(AssetHandle handle) const
		{
			if (!m_Assets.contains(handle))
				return AssetState::Unloaded;
			if (m_Held.contains(handle))
				return AssetState::Loading;
			return m_Released.contains(handle) ? AssetState::Unloaded : AssetState::Loaded;
		}

		const AssetMetadata* InMemoryAssetManager::GetMetadata(AssetHandle /*handle*/) const
		{
			return nullptr;
		}

		AssetType InMemoryAssetManager::GetAssetType(AssetHandle handle) const
		{
			const auto found = m_Assets.find(handle);
			return found != m_Assets.end() ? found->second->GetAssetType() : AssetType::None;
		}

		std::optional<AssetHandle> InMemoryAssetManager::Resolve(std::string_view reference) const
		{
			for (const auto& [handle, path] : m_Paths)
				if (path == reference)
					return handle;
			for (const auto& [handle, asset] : m_Assets)
			{
				static_cast<void>(asset);
				if (handle.ToString() == reference || GetReferencePath(handle) == reference)
					return handle;
			}
			for (const BuiltinAssetEntry& builtin : GetProceduralBuiltinEntries())
				if (builtin.Path == reference || builtin.Handle.ToString() == reference)
					return builtin.Handle;
			return std::nullopt;
		}

		std::string InMemoryAssetManager::GetReferencePath(AssetHandle handle) const
		{
			const auto path = m_Paths.find(handle);
			if (path != m_Paths.end())
				return path->second;
			const std::span<const BuiltinAssetEntry> builtins = GetProceduralBuiltinEntries();
			const auto builtin = std::ranges::find(builtins, handle, &BuiltinAssetEntry::Handle);
			return builtin != builtins.end() ? builtin->Path : std::format("Assets/Test/{}", handle);
		}

	}

}
