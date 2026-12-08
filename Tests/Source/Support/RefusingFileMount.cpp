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

		Status RefusingFileMount::Refuse(const VfsPath& path)
		{
			if (!m_Refusing || path.GetPath() != m_Path)
				return {};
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
