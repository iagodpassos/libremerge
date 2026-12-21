// LibreMerge: upstream's Externals/crystaledit/test/SqlTests.cpp (Visual
// Studio's CppUnitTest), its lines and checks as they are there, on
// GoogleTest; not wide, a tchar_t is a char of UTF-8 here.
#include "pch.h"
#include <gtest/gtest.h>
#include <vector>
#include "parsers/crystallineparser.h"
#include "SyntaxColors.h"

namespace
{
static int ColorAt(const std::vector<CrystalLineParser::TEXTBLOCK>& blocks,
					 int position)
{
	int color = COLORINDEX_NORMALTEXT;
	for (const auto& block : blocks)
	  {
		if (block.m_nCharPos > position)
		  break;
		color = block.m_nColorIndex;
	  }
	return color;
}

static unsigned ParseDefault(unsigned cookie, const tchar_t* line,
							   std::vector<CrystalLineParser::TEXTBLOCK>& blocks)
{
	return CrystalLineParser::ParseLineSql(cookie, line,
											static_cast<int>(tc::tcslen(line)),
											&blocks);
}

static unsigned ParsePostgreSql(unsigned cookie, const tchar_t* line,
								  std::vector<CrystalLineParser::TEXTBLOCK>& blocks)
{
	return CrystalLineParser::ParseLineSqlPostgreSql(cookie, line,
													  static_cast<int>(tc::tcslen(line)),
													  &blocks);
}

static unsigned ParseMySql(unsigned cookie, const tchar_t* line,
							 std::vector<CrystalLineParser::TEXTBLOCK>& blocks)
{
	return CrystalLineParser::ParseLineSqlMySql(cookie, line,
												 static_cast<int>(tc::tcslen(line)),
												 &blocks);
}
}

TEST(SqlParser, TSqlBracketIdentifierContinuesAcrossLines)
{
	std::vector<CrystalLineParser::TEXTBLOCK> blocks;
	unsigned cookie = ParseDefault(0, _T("SELECT [name"), blocks);
	EXPECT_EQ(static_cast<unsigned>(COOKIE_SQL_QUOTED_IDENTIFIER | COOKIE_SQL_BRACKET_IDENTIFIER), cookie);

	blocks.clear();
	cookie = ParseDefault(cookie, _T("#name] SELECT 1"), blocks);
	EXPECT_EQ(0u, cookie);
}

TEST(SqlParser, PostgreSqlEscapeStringContinuesAcrossLines)
{
	std::vector<CrystalLineParser::TEXTBLOCK> blocks;
	unsigned cookie = ParsePostgreSql(0, R"(SELECT E'it\'s still)", blocks);
	EXPECT_TRUE((cookie & COOKIE_CHAR) != 0);
	EXPECT_TRUE((cookie & COOKIE_SQL_POSTGRES_ESCAPE_STRING) != 0);

	blocks.clear();
	cookie = ParsePostgreSql(cookie, R"(open'; SELECT 1)", blocks);
	EXPECT_EQ(0u, cookie);
}

TEST(SqlParser, MySqlBacktickIdentifierIgnoresHashOnContinuationLine)
{
	std::vector<CrystalLineParser::TEXTBLOCK> blocks;
	unsigned cookie = ParseMySql(0, _T("SELECT `name"), blocks);
	EXPECT_EQ(static_cast<unsigned>(COOKIE_SQL_QUOTED_IDENTIFIER), cookie);

	blocks.clear();
	cookie = ParseMySql(cookie, _T("#name` SELECT 1"), blocks);
	EXPECT_EQ(0u, cookie);
}

TEST(SqlParser, MySqlHashCommentEndsAtNewline)
{
	std::vector<CrystalLineParser::TEXTBLOCK> blocks;
	const unsigned cookie = ParseMySql(0, R"(# note\)", blocks);
	EXPECT_EQ(0u, cookie);
}

TEST(SqlParser, ExecutableCommentIsMySqlSpecific)
{
	std::vector<CrystalLineParser::TEXTBLOCK> blocks;
	unsigned cookie = ParseMySql(0, R"(/*! SELECT 1)", blocks);
	EXPECT_EQ(static_cast<unsigned>(COOKIE_EXT_EXECUTABLE_COMMENT), cookie);

	blocks.clear();
	cookie = ParsePostgreSql(0, R"(/*! SELECT 1)", blocks);
	EXPECT_EQ(static_cast<unsigned>(COOKIE_EXT_COMMENT), cookie);
}

TEST(SqlParser, PostgreSqlArrayBracketIsNotQuotedIdentifier)
{
	std::vector<CrystalLineParser::TEXTBLOCK> blocks;
	const unsigned cookie = ParsePostgreSql(0, _T("SELECT ARRAY [1, /* comment */ 2]"), blocks);
	EXPECT_EQ(0u, cookie);
	EXPECT_EQ(static_cast<int>(COLORINDEX_COMMENT), ColorAt(blocks, 17));
}
