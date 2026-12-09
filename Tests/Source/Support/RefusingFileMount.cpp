#include "TestsPCH.h"
#include "Support/RefusingFileMount.h"

#include <utility>

namespace Engine {

	namespace Test {

		RefusingFileMount::RefusingFileMount(Scope<IMount> inner, std::string path, ErrorCode code)
			: m_Inner(std::move(inner)), m_Path(std::move(path)), m_Code(code)
		{
		}

		Status RefusingFileMount::WriteFileAtomic(const VfsPath& path, std::span<const std::byte> data)
		{
			ENGINE_TRY(Refuse(path));
			return m_Inner->WriteFileAtomic(path, data);
		}

		Status RefusingFileMount::WriteNewFile(const VfsPath& path, std::span<const std::byte> data)
		{
			ENGINE_TRY(Refuse(path));
			return m_Inner->WriteNewFile(path, data);
		}

		void RefusingFileMount::SetRefusing(bool refusing)
		{
			std::scoped_lock lock(m_Mutex);
			m_Refusing = refusing;
			m_InWindow = false;
		}

		void RefusingFileMount::RefuseWindow(uint32_t passes, uint32_t refusals)
		{
			std::scoped_lock lock(m_Mutex);
			m_Refusing = true;
			m_InWindow = true;
			m_PassesLeft = passes;
			m_RefusalsLeft = refusals;
		}

		void RefusingFileMount::SetCode(ErrorCode code)
		{
			std::scoped_lock lock(m_Mutex);
			m_Code = code;
		}

		uint32_t RefusingFileMount::GetRefusals() const
		{
			std::scoped_lock lock(m_Mutex);
			return m_Refusals;
		}

		Status RefusingFileMount::Refuse(const VfsPath& path)
		{
			if (path.GetPath() != m_Path)
				return {};
			std::scoped_lock lock(m_Mutex);
			if (!m_Refusing)
				return {};
			if (m_InWindow)
			{
				if (m_PassesLeft > 0)
				{
					--m_PassesLeft;
					return {};
				}
				if (m_RefusalsLeft == 0)
				{
					m_Refusing = false;
					m_InWindow = false;
					return {};
				}
				--m_RefusalsLeft;
			}
			++m_Refusals;
			return MakeError(m_Code, "cannot replace '{}': refused by the test's stand-in for the operating system", path.ToString());
		}

		RefusingFileMount& InstallRefusingFileMount(VirtualFileSystem& vfs, std::string_view scheme, std::string path, ErrorCode code)
		{
			Result<Scope<IMount>> inner = vfs.Unmount(scheme);
			REQUIRE_MESSAGE(inner.has_value(), inner.error().ToString());
			Scope<RefusingFileMount> mount = CreateScope<RefusingFileMount>(std::move(*inner), std::move(path), code);
			RefusingFileMount& installed = *mount;
			REQUIRE(vfs.Mount(scheme, std::move(mount)).has_value());
			return installed;
		}

	}

}
