-- libunibreak (https://github.com/adah1972/libunibreak), vendored at libunibreak_8_0_1 (commit
-- ff24f284a567a006c183b3507b6c650d6ec68b94). See VENDOR.md. The Unicode line breaking algorithm (UAX #14, Unicode 17.0)
-- behind Renderer/TextLineBreaks.h (M53, Docs/Decisions/0072-m53-fonts-from-text.md decision 3). Upstream's line breaker
-- and the files it needs, unmodified, as one C static library: the sources upstream's own build compiles for it, without
-- linebreakauxdata.c and eastasianwidthdata.c, which linebreak.c and eastasianwidthdef.c include.
--
-- Consumers (Dependencies.lua UseLibunibreak(); only Renderer/TextLineBreaks.cpp includes linebreak.h,
-- Scripts/ModuleRules.json) define none of the UNIBREAK_ and UB_ families. Every executable links the library: the
-- Runtime's UI text is measured with it.
--
-- Floating point: the precise model without contraction, like SheenBidi and every first-party project (Architecture
-- §2.2): the library's results reach the UI's layout, which must be identical in every configuration (it computes no
-- floating-point value today; the rule keeps it so). Scripts/CheckBuildConfig.py checks it (PRECISE_VENDOR_PROJECTS,
-- the FastMathLibunibreak fixture).

project "libunibreak"
	kind "StaticLib"
	language "C"
	staticruntime "off"

	targetdir ("%{wks.location}/bin/" .. OutputDir .. "/%{prj.name}")
	objdir ("%{wks.location}/bin-int/" .. OutputDir .. "/%{prj.name}")

	files
	{
		"src/*.h",
		"src/*.c",
	}

	-- Included by linebreak.c and eastasianwidthdef.c, never compiled on their own.
	removefiles
	{
		"src/linebreakauxdata.c",
		"src/eastasianwidthdata.c",
	}

	includedirs { "src" }

	-- MSVC: /fp:precise (premake "Default"), which never contracts into FMA.
	floatingpoint "Default"

	filter "system:windows"
		systemversion "latest"

	filter "system:linux"
		pic "On"

	-- GCC and Clang: precise without contraction (GCC's C default is -ffp-contract=fast; premake's xcode4 generator adds
	-- -ffast-math for optimize "Full", which -fno-fast-math turns back off), as in Vendor/SheenBidi/premake5.lua.
	filter { "toolset:gcc or clang", "action:not vs*" }
		buildoptions { "-fno-fast-math", "-ffp-contract=off" }

	-- clang-cl (the portability build of Architecture §15.8): the same options through /clang:.
	filter { "toolset:clang", "action:vs*" }
		buildoptions { "/clang:-fno-fast-math", "/clang:-ffp-contract=off" }

	filter "configurations:Debug"
		runtime "Debug"
		symbols "on"

	filter "configurations:Release"
		runtime "Release"
		optimize "on"
		symbols "on"

	filter "configurations:Dist"
		runtime "Release"
		optimize "full"
		symbols "off"

	filter {}
