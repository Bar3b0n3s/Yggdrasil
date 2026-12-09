#pragma once

#include "Engine/Core/Base.h"
#include "Engine/Core/Error.h"
#include "Engine/Core/Result.h"
#include "Engine/Core/VirtualFileSystem.h"

#include <cstdint>
#include <mutex>
#include <span>
#include <string>
#include <string_view>
#include <vector>

// A stand-in for an operating system that refuses to write one file (Docs/Decisions/0085-phase-12-setup.md decision 3): on
// Windows a reader in another process that holds the file open without sharing deletion makes the rename that replaces it
// fail with PermissionDenied (Engine/Platform/PublishedFile.h), and a full disk fails any write with Io. The refusal lasts
// exactly as long as the test says, so no outcome depends on timing.

namespace Engine {

	namespace Test {

		// A mount around another that, while it refuses, fails every write of one file (WriteFileAtomic and WriteNewFile) with
		// one error code before the wrapped mount sees it, and counts those refusals. It can also refuse a window of the
		// file's writes: let some through, refuse some, then let every later one through (RefuseWindow). Every other call, and
		// the file's writes while it does not refuse, go to the wrapped mount unchanged. Thread-safe, like every mount.
		class RefusingFileMount final : public IMount
		{
		public:
			// Wraps `inner` and refuses the writes of `path` (mount-relative, '/' separators) with `code`; it starts refusing.
			RefusingFileMount(Scope<IMount> inner, std::string path, ErrorCode code);

			// Starts refusing every write of the file, or stops refusing (ending a window too).
			void SetRefusing(bool refusing);
			// Lets the file's next `passes` writes through, refuses the `refusals` writes after them, then lets every later one
			// through: a refusal that starts at a chosen write and ends by itself.
			void RefuseWindow(uint32_t passes, uint32_t refusals);
			// The code of the refusals from now on.
			void SetCode(ErrorCode code);
			// The number of the file's writes refused so far.
			[[nodiscard]] uint32_t GetRefusals() const;

			[[nodiscard]] Result<Buffer> ReadFile(const VfsPath& path) const override { return m_Inner->ReadFile(path); }
			[[nodiscard]] Result<Scope<IFileStream>> Open(const VfsPath& path) const override { return m_Inner->Open(path); }
			[[nodiscard]] Status WriteFileAtomic(const VfsPath& path, std::span<const std::byte> data) override;
			[[nodiscard]] Status WriteNewFile(const VfsPath& path, std::span<const std::byte> data) override;
			[[nodiscard]] Result<FileInfo> GetInfo(const VfsPath& path) const override { return m_Inner->GetInfo(path); }
			[[nodiscard]] Result<std::vector<VfsEntry>> List(const VfsPath& directory, bool recursive) const override { return m_Inner->List(directory, recursive); }
			[[nodiscard]] Status CreateDirectories(const VfsPath& directory) override { return m_Inner->CreateDirectories(directory); }
			[[nodiscard]] Status Remove(const VfsPath& path) override { return m_Inner->Remove(path); }
			[[nodiscard]] Status RemoveEmptyDirectory(const VfsPath& directory) override { return m_Inner->RemoveEmptyDirectory(directory); }
			[[nodiscard]] Status Move(const VfsPath& from, const VfsPath& to) override { return m_Inner->Move(from, to); }
			[[nodiscard]] MountAccess GetAccess() const override { return m_Inner->GetAccess(); }
		private:
			// The refusal of a write of `path` while refusing; success otherwise (the write goes on).
			[[nodiscard]] Status Refuse(const VfsPath& path);
		private:
			Scope<IMount> m_Inner;
			std::string m_Path;
			mutable std::mutex m_Mutex; // guards the members below
			ErrorCode m_Code = ErrorCode::Io;
			bool m_Refusing = true;
			bool m_InWindow = false;     // RefuseWindow's counts apply
			uint32_t m_PassesLeft = 0;   // the window's writes still let through before it refuses
			uint32_t m_RefusalsLeft = 0; // the window's refusals still to come
			uint32_t m_Refusals = 0;
		};

		// Puts a RefusingFileMount (refusing at once) around the mount of `scheme` in `vfs` and returns it. `vfs` owns it
		// while it is mounted: the reference is a documented back-reference, valid until the scheme is unmounted (an editor
		// unmounts project:// when its project closes). Fails the running test case when the scheme is not mounted.
		[[nodiscard]] RefusingFileMount& InstallRefusingFileMount(VirtualFileSystem& vfs, std::string_view scheme, std::string path, ErrorCode code);

	}

}
