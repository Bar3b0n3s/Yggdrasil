-- Fixture for Scripts/CheckBuildConfig.py (Docs/Decisions/0072-m53-fonts-from-text.md decision 5): the real workspace
-- with one defect, on which the check must fail. Run:
-- python Scripts/CheckBuildConfig.py --workspace Tests/Data/BuildConfig/FastMathLibunibreak
--
-- Defect: libunibreak is built with floatingpoint "Fast" (MSVC /fp:fast, GCC/Clang -ffast-math) instead of the precise
-- model. Its line-break opportunities reach the UI's layout, which must be identical in every configuration
-- (Architecture §2.2).

include "../../../.."

workspace (WorkspaceName)

project "libunibreak"
	floatingpoint "Fast"
