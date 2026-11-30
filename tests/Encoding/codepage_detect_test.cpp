#include "pch.h"
#include <gtest/gtest.h>
#include "codepage_detect.h"
#include "charsets.h"

namespace
{
	// The fixture for testing paths functions.
	class CodepageDetectTest : public testing::Test
	{
	protected:
		// You can remove any or all of the following functions if its body
		// is	empty.

		CodepageDetectTest()
		{
			// You can do set-up work for each test	here.
			charsets_init();
		}

		virtual ~CodepageDetectTest()
		{
			// You can do clean-up work	that doesn't throw exceptions here.
			charsets_cleanup();
		}

		// If	the	constructor	and	destructor are not enough for setting up
		// and cleaning up each test, you can define the following methods:

		virtual void SetUp()
		{
			// The expectations below assume a Windows-ANSI default codepage;
			// on POSIX the natural default is UTF-8, so pin one for the test.
			m_oldCodepage = ucr::getDefaultCodepage();
			ucr::setDefaultCodepage(1252);
		}

		virtual void TearDown()
		{
			ucr::setDefaultCodepage(m_oldCodepage);
		}

		int m_oldCodepage = 0;

		// Objects declared here can be used by all tests in the test case for Foo.
	};

	TEST_F(CodepageDetectTest, GuessCodepageEncoding0)
	{
		FileTextEncoding enc;
		enc = codepage_detect::Guess(_T("../../Data/Unicode/UCS-2LE/DiffItem.h"), 0);
		EXPECT_EQ(1200, enc.m_codepage);
		EXPECT_EQ(true, enc.m_bom);
		EXPECT_EQ(ucr::UCS2LE, enc.m_unicoding);
		enc = codepage_detect::Guess(_T("../../Data/Unicode/UCS-2BE/DiffItem.h"), 0);
		EXPECT_EQ(1201, enc.m_codepage);
		EXPECT_EQ(true, enc.m_bom);
		EXPECT_EQ(ucr::UCS2BE, enc.m_unicoding);
		enc = codepage_detect::Guess(_T("../../Data/Unicode/UTF-8/DiffItem.h"), 0);
		EXPECT_EQ(65001, enc.m_codepage);
		EXPECT_EQ(true, enc.m_bom);
		EXPECT_EQ(ucr::UTF8, enc.m_unicoding);
		enc = codepage_detect::Guess(_T("../../Data/Unicode/UTF-8-NOBOM/DiffItem.h"), 0);
		EXPECT_EQ(ucr::getDefaultCodepage(), enc.m_codepage);
		EXPECT_EQ(false, enc.m_bom);
		EXPECT_EQ(ucr::NONE, enc.m_unicoding);

		enc = codepage_detect::Guess(_T("abcdefg12345"), 0);
		EXPECT_EQ(ucr::getDefaultCodepage(), enc.m_codepage);
		EXPECT_EQ(false, enc.m_bom);
		EXPECT_EQ(ucr::NONE, enc.m_unicoding);
	}

	TEST_F(CodepageDetectTest, GuessCodepageEncoding1)
	{
		FileTextEncoding enc;
		enc = codepage_detect::Guess(_T("../../Data/Unicode/UTF-8-NOBOM/DiffItem.h"), 1);
		EXPECT_EQ(65001, enc.m_codepage);
		EXPECT_EQ(false, enc.m_bom);
		EXPECT_EQ(ucr::UTF8, enc.m_unicoding);

		enc = codepage_detect::Guess(_T("../../Data/Docs/Manual/English/About_Doc.xml"), 1);
		EXPECT_EQ(65001, enc.m_codepage);
		EXPECT_EQ(false, enc.m_bom);
		EXPECT_EQ(ucr::UTF8, enc.m_unicoding);

		enc = codepage_detect::Guess(_T("../../Data/Docs/Developers/readme-developers.html"), 1);
		EXPECT_EQ(28591, enc.m_codepage);
		EXPECT_EQ(false, enc.m_bom);
		EXPECT_EQ(ucr::NONE, enc.m_unicoding);
	}


	// LibreMerge: the declared encoding only when it fits the bytes
	// (WinMerge #3800, which came with no test)
	std::string Utf16(const std::string& text, bool bigEndian)
	{
		std::string bytes;
		for (char ch : text)
		{
			if (bigEndian)
				bytes += '\0';
			bytes += ch;
			if (!bigEndian)
				bytes += '\0';
		}
		return bytes;
	}

	FileTextEncoding GuessText(const String& ext, const std::string& bytes)
	{
		return codepage_detect::Guess(ext, bytes.data(), bytes.size(), 1);
	}

	// in UTF-8, with a character outside ASCII: a file of ASCII alone reads
	// in the default codepage
	const char kUtf8Text[] = "\xc3\xa7";

	std::string XmlDeclaring(const std::string& encoding, const std::string& text)
	{
		return "<?xml version=\"1.0\" encoding=\"" + encoding + "\"?>\n<a>" + text + "</a>\n";
	}

	std::string HtmlDeclaring(const std::string& charset, const std::string& text)
	{
		return "<html><head><meta http-equiv=\"Content-Type\" content=\"text/html; charset="
			+ charset + "\"></head><body>" + text + "</body></html>\n";
	}

	TEST_F(CodepageDetectTest, DeclaredUtf16OfABytewiseFileIsNotTaken)
	{
		for (const char *name : { "UTF-16", "UTF-16LE", "UTF-16BE", "ISO-10646-UCS-2" })
		{
			EXPECT_EQ(65001, GuessText(_T(".xml"), XmlDeclaring(name, kUtf8Text)).m_codepage) << name;
			EXPECT_EQ(65001, GuessText(_T(".html"), HtmlDeclaring(name, kUtf8Text)).m_codepage) << name;
			EXPECT_EQ(1252, GuessText(_T(".xml"), XmlDeclaring(name, "x")).m_codepage) << name;
			EXPECT_EQ(1252, GuessText(_T(".html"), HtmlDeclaring(name, "x")).m_codepage) << name;
		}
	}

	TEST_F(CodepageDetectTest, DeclaredEncodingWithNoCodepageIsNotTaken)
	{
		EXPECT_EQ(65001, GuessText(_T(".xml"), XmlDeclaring("UTF-32", kUtf8Text)).m_codepage);
		EXPECT_EQ(65001, GuessText(_T(".html"), HtmlDeclaring("UTF-32", kUtf8Text)).m_codepage);
	}

	TEST_F(CodepageDetectTest, Utf16XmlWithNoBomTakesItsByteOrderFromTheBytes)
	{
		for (const char *name : { "UTF-16", "UTF-8" })
		{
			EXPECT_EQ(1200, GuessText(_T(".xml"), Utf16(XmlDeclaring(name, "x"), false)).m_codepage) << name;
			EXPECT_EQ(1201, GuessText(_T(".xml"), Utf16(XmlDeclaring(name, "x"), true)).m_codepage) << name;
		}
	}

	TEST_F(CodepageDetectTest, DeclaredEncodingThatFitsIsStillTaken)
	{
		EXPECT_EQ(28591, GuessText(_T(".xml"), XmlDeclaring("ISO-8859-1", "\xe7")).m_codepage);
		EXPECT_EQ(28591, GuessText(_T(".html"), HtmlDeclaring("ISO-8859-1", "\xe7")).m_codepage);
		EXPECT_EQ(65001, GuessText(_T(".xml"), XmlDeclaring("unknown-name", kUtf8Text)).m_codepage);
	}

}  // namespace
