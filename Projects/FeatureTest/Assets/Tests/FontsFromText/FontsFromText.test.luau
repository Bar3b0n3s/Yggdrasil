--!strict
-- Fonts from text (M53, Docs/Decisions/0072-m53-fonts-from-text.md decisions 3D to 3G): Scaffold/FontsFromText.jsonl made
-- FontsFromText.stringtable (en, he and ja; Farewell has no Hebrew) and imported Noto Sans Hebrew with StringTables naming
-- it, Locales ["he"] and Characters an alef no string holds, so the font bakes exactly the table's Hebrew strings and
-- Farewell's English fallback beside ASCII and Latin-1. The suite runs in the he locale in Editor, Release and Dist: it
-- lists the table's locales (the table's order) and keys (byte order), and draws a Hebrew string in the gathered font.
local TABLE = "Assets/Localization/FontsFromText.stringtable"
local FONT = "Assets/Fonts/FontsFromText/NotoSansHebrew-Regular.ttf"

return Test.Suite("FontsFromText", function()
	Test.Case("Loc lists the table's locales in its order and its keys in byte order", function()
		local strings = Assets.Load(TABLE)
		assert(strings, `{TABLE} loads`)
		Test.ExpectEqual(table.concat(Loc.GetLocales(strings), ","), "en,he,ja", "the table's order, the fallback first")
		Test.ExpectEqual(table.concat(Loc.GetKeys(strings), ","), "Farewell,Greeting,Title", "sorted by their bytes")
	end)

	Test.Case("a label draws the table's Hebrew in the font baked from it", function()
		Test.ExpectEqual(Scene.GetName(), "FontsFromText")
		Test.ExpectEqual(Loc.GetLocale(), "he")
		local strings = Assets.Load(TABLE)
		assert(strings, `{TABLE} loads`)
		local font = Assets.Load(FONT)
		assert(font, `{FONT} loads`)
		Test.ExpectEqual(Assets.GetType(font), "Font")
		local label = Scene.FindByName("Greeting")
		assert(label ~= nil, "Greeting is in FontsFromText.scene")
		local text = label.UiText :: UiText
		Test.ExpectEqual(text.Font, font, "the label's font, gathered from the table")
		text.Text = Loc.Get(strings, "Greeting")
		Test.ExpectEqual(text.Text, "שלום", "the he locale's string")
		Test.ExpectEqual(Loc.Get(strings, "Farewell"), "Goodbye", "an entry without Hebrew reads the fallback's")
	end)
end)
