// SPDX-License-Identifier: GPL-3.0-or-later
#include "pch.h"

#include "SyntaxHighlighter.h"

#include <QCoreApplication>

#include <QFileInfo>
#include <QTextBlock>
#include <QTextDocument>
#include <string>
#include <vector>

#include "ISyntaxParser.h"
#include "ITextBuffer.h"
#include "OptionsDef.h"
#include "OptionsMgr.h"
#include "SyntaxColors.h"
#include "SyntaxParserRegistry.h"
#include "TextDefinition.h"
#include "Theme.h"
#include "TreeSitterParser.h"

namespace
{

/** Build the byte→UTF-16 offset map for one line. */
std::vector<int> byteToU16Map(const QString &text, int byteLength)
{
	std::vector<int> map(byteLength + 1, text.size());
	int bytePos = 0;
	for (int i = 0; i < text.size();)
	{
		const QChar ch = text.at(i);
		int u16len = 1;
		char32_t cp = ch.unicode();
		if (ch.isHighSurrogate() && i + 1 < text.size() && text.at(i + 1).isLowSurrogate())
		{
			cp = QChar::surrogateToUcs4(ch, text.at(i + 1));
			u16len = 2;
		}
		const int u8len = cp < 0x80 ? 1 : cp < 0x800 ? 2 : cp < 0x10000 ? 3 : 4;
		for (int b = 0; b < u8len && bytePos + b <= byteLength; ++b)
			map[bytePos + b] = i;
		bytePos += u8len;
		i += u16len;
	}
	return map;
}

} // namespace

/** The document's lines as the engine's parsers read them (UTF-8), taken
    when it is parsed again. */
class DocumentTextBuffer : public LangServices::ITextBuffer
{
public:
	void load(const QTextDocument *document)
	{
		m_lines.clear();
		m_lines.reserve(static_cast<size_t>(document->blockCount()));
		for (QTextBlock block = document->begin(); block.isValid(); block = block.next())
			m_lines.push_back(block.text().toStdString());
	}
	/** Whether the blocks from one position to another read as when they
	    were taken (a reformat marks blocks dirty without changing them). */
	bool same(const QTextDocument *document, int from, int to) const
	{
		if (document->blockCount() != GetLineCount())
			return false;
		const QTextBlock last = document->findBlock(to);
		for (QTextBlock block = document->findBlock(from); block.isValid(); block = block.next())
		{
			if (block.text().toStdString() != m_lines[static_cast<size_t>(block.blockNumber())])
				return false;
			if (block == last)
				break;
		}
		return true;
	}

	int GetLineCount() const override { return static_cast<int>(m_lines.size()); }
	const tchar_t *GetLineChars(int line) const override { return m_lines[static_cast<size_t>(line)].c_str(); }
	int GetLineLength(int line) const override
	{
		return static_cast<int>(m_lines[static_cast<size_t>(line)].size());
	}
	int GetFullLineLength(int line) const override
	{
		return GetLineLength(line) + (line + 1 < GetLineCount() ? 1 : 0);
	}

private:
	std::vector<std::string> m_lines;
};

SyntaxHighlighter::SyntaxHighlighter(QTextDocument *document, const QString &filePath)
	: SyntaxHighlighter(document, definitionForPath(filePath))
{
}

LangServices::TextDefinition *SyntaxHighlighter::definitionForPath(const QString &filePath)
{
	const std::string ext = QFileInfo(filePath).suffix().toLower().toStdString();
	return ext.empty() ? nullptr : LangServices::GetTextType(ext.c_str());
}

QString SyntaxHighlighter::typeName(int type)
{
	// WinMerge's IDS_COLORSCHEME_* (Merge.rc), by LanguageId, the names
	// its catalogs leave as they are untranslated; LibreMerge's ABL is its
	// own, and WinMerge's RTF is not built here
	static const std::pair<int, const char *> names[] = {
		{ LangServices::SRC_PLAIN, QT_TRANSLATE_NOOP("SyntaxHighlighter", "No Highlighting") },
		{ LangServices::SRC_ABAP, "ABAP" },
		{ LangServices::SRC_ABL, "ABL/Progress 4GL" },
		{ LangServices::SRC_ADA, "Ada" },
		{ LangServices::SRC_ASP, "ASP" },
		{ LangServices::SRC_AUTOIT, "AutoIt" },
		{ LangServices::SRC_BASIC, "Basic" },
		{ LangServices::SRC_BATCH, "Batch" },
		{ LangServices::SRC_C, "C/C++" },
		{ LangServices::SRC_COBOL, "COBOL" },
		{ LangServices::SRC_CSHARP, "C#" },
		{ LangServices::SRC_CSS, "CSS" },
		{ LangServices::SRC_DCL, "DCL" },
		{ LangServices::SRC_DLANG, "D" },
		{ LangServices::SRC_FORTRAN, "Fortran" },
		{ LangServices::SRC_FSHARP, "F#" },
		{ LangServices::SRC_FSHARP_SIGNATURE, "F# Signature" },
		{ LangServices::SRC_GO, "Go" },
		{ LangServices::SRC_HTML, "HTML" },
		{ LangServices::SRC_INI, "INI" },
		{ LangServices::SRC_INNOSETUP, "InnoSetup" },
		{ LangServices::SRC_INSTALLSHIELD, "InstallShield" },
		{ LangServices::SRC_JAVA, "Java" },
		{ LangServices::SRC_JAVASCRIPT, "JavaScript" },
		{ LangServices::SRC_JSON, "JSON" },
		{ LangServices::SRC_LISP, "AutoLISP" },
		{ LangServices::SRC_LUA, "Lua" },
		{ LangServices::SRC_MARKDOWN, "Markdown" },
		{ LangServices::SRC_MATLAB, "MATLAB" },
		{ LangServices::SRC_NSIS, "NSIS" },
		{ LangServices::SRC_PASCAL, "Pascal" },
		{ LangServices::SRC_PERL, "Perl" },
		{ LangServices::SRC_PHP, "PHP" },
		{ LangServices::SRC_PO, QT_TRANSLATE_NOOP("SyntaxHighlighter", "Portable Object") },
		{ LangServices::SRC_POWERSHELL, "PowerShell" },
		{ LangServices::SRC_PROPERTIES, "Properties" },
		{ LangServices::SRC_PYTHON, "Python" },
		{ LangServices::SRC_REXX, "REXX" },
		{ LangServices::SRC_RSRC, QT_TRANSLATE_NOOP("SyntaxHighlighter", "Resources") },
		{ LangServices::SRC_RUBY, "Ruby" },
		{ LangServices::SRC_RUST, "Rust" },
		{ LangServices::SRC_SGML, "SGML" },
		{ LangServices::SRC_SH, QT_TRANSLATE_NOOP("SyntaxHighlighter", "Shell") },
		{ LangServices::SRC_SIOD, "SIOD" },
		{ LangServices::SRC_SMARTY, "Smarty" },
		{ LangServices::SRC_SQL, "SQL (T-SQL)" },
		{ LangServices::SRC_SQL_POSTGRESQL, "SQL (PostgreSQL)" },
		{ LangServices::SRC_SQL_MYSQL, "SQL (MySQL/MariaDB)" },
		{ LangServices::SRC_TCL, "TCL" },
		{ LangServices::SRC_TEX, "TEX" },
		{ LangServices::SRC_TOML, "TOML" },
		{ LangServices::SRC_TSX, "TypeScript JSX" },
		{ LangServices::SRC_TYPESCRIPT, "TypeScript" },
		{ LangServices::SRC_VERILOG, "Verilog" },
		{ LangServices::SRC_VHDL, "VHDL" },
		{ LangServices::SRC_XML, "XML" },
		{ LangServices::SRC_YAML, "YAML" },
	};
	for (const auto &[id, name] : names)
		if (id == type)
			return QCoreApplication::translate("SyntaxHighlighter", name);
	return QString();
}

SyntaxHighlighter::SyntaxHighlighter(QTextDocument *document, LangServices::TextDefinition *def)
	// the document comes last (setDocument below): a parser of the whole
	// document then hears of an edit before the highlighting does
	: QSyntaxHighlighter(static_cast<QObject *>(document))
{
	// WinMerge's "Highlight syntax" off: plain text (SRC_PLAIN)
	const COptionsMgr *options = GetOptionsMgr();
	if (options != nullptr && !options->GetBool(OPT_SYNTAX_HIGHLIGHT))
		def = nullptr;
	m_type = def != nullptr ? static_cast<int>(def->type) : static_cast<int>(LangServices::SRC_PLAIN);
	if (def != nullptr && def->type != LangServices::LanguageId::SRC_PLAIN)
	{
		// the parser WinMerge's view takes, the registry's for the
		// language; a built-in one runs here line by line
		auto parser = LangServices::SyntaxParserRegistry::GetInstance().CreateParser(def->type);
		if (std::dynamic_pointer_cast<CTreeSitterParser>(parser))
		{
			m_buffer = std::make_unique<DocumentTextBuffer>();
			m_parser = parser;
			m_parser->SetTextBuffer(m_buffer.get());
			connect(document, &QTextDocument::contentsChange, this, &SyntaxHighlighter::documentChanged);
			// an edit can change the colors of lines far from it (a string
			// opened): all of them, once the typing stops
			m_rehighlightTimer.setSingleShot(true);
			m_rehighlightTimer.setInterval(250);
			connect(&m_rehighlightTimer, &QTimer::timeout, this, [this]() {
				m_rehighlighting = true;
				rehighlight();
				m_rehighlighting = false;
			});
		}
		else if (parser)
			m_parse = GetParseFunc(def->type);
		if (hasLanguage())
			m_languageName = QString::fromUtf8(def->name);
	}
	setDocument(document);
	if (!hasLanguage())
		return;

	// foreground only (the differences own the background): the colors and
	// the bold of the color scheme (SyntaxColors, COLORINDEX_*), the
	// normal text left to the pane's own color
	for (const int index : { COLORINDEX_KEYWORD, COLORINDEX_FUNCNAME, COLORINDEX_COMMENT,
			COLORINDEX_NUMBER, COLORINDEX_OPERATOR, COLORINDEX_STRING,
			COLORINDEX_PREPROCESSOR, COLORINDEX_USER1, COLORINDEX_USER2 })
	{
		if (index < 0 || index >= kFormatCount)
			continue;
		m_formats[index].setForeground(lm::syntaxColor(index));
		if (lm::syntaxBold(index))
			m_formats[index].setFontWeight(QFont::Bold);
	}
}

SyntaxHighlighter::~SyntaxHighlighter()
{
	// QSyntaxHighlighter's destructor takes the colors off the document,
	// which tells of it: not to this part of the object, gone by then
	if (QTextDocument *doc = document())
		disconnect(doc, &QTextDocument::contentsChange, this, &SyntaxHighlighter::documentChanged);
	m_rehighlightTimer.stop();
}

void SyntaxHighlighter::documentChanged(int position, int removed, int added)
{
	(void)removed;
	if (m_rehighlighting)
		return;
	if (!m_stale && m_buffer->same(document(), position, position + added))
		return;
	m_stale = true;
	m_rehighlightTimer.start();
}

void SyntaxHighlighter::highlightBlock(const QString &text)
{
	if (m_parser != nullptr)
	{
		// parsed again once after a change (CTreeSitterParser's lazy reparse)
		if (m_stale)
		{
			m_buffer->load(document());
			m_parser->Invalidate();
			m_stale = false;
		}
		const int line = currentBlock().blockNumber();
		if (line >= 0 && line < m_buffer->GetLineCount())
			applyBlocks(text, text.toUtf8(), m_parser->ParseLine(line));
		return;
	}
	if (m_parse == nullptr)
		return;

	// Qt's "no state" is -1; any other value is the parser's cookie, which
	// may have its high bit set (F#'s comment depth from 128 levels up)
	const int previous = previousBlockState();
	const unsigned cookieIn = previous == -1 ? 0 : static_cast<unsigned>(previous);

	const QByteArray utf8 = text.toUtf8();
	std::vector<LangServices::TEXTBLOCK> blocks;
	const unsigned cookieOut = m_parse(cookieIn, utf8.constData(),
		static_cast<int>(utf8.size()), &blocks);
	setCurrentBlockState(static_cast<int>(cookieOut));
	applyBlocks(text, utf8, blocks);
}

std::vector<LangServices::TEXTBLOCK> SyntaxHighlighter::lineBlocks(const QTextBlock &block)
{
	std::vector<LangServices::TEXTBLOCK> blocks;
	if (!block.isValid() || block.document() != document())
		return blocks;
	const QString text = block.text();
	const QByteArray utf8 = text.toUtf8();
	if (m_parser != nullptr)
	{
		if (m_stale)
		{
			m_buffer->load(document());
			m_parser->Invalidate();
			m_stale = false;
		}
		if (block.blockNumber() < m_buffer->GetLineCount())
			blocks = m_parser->ParseLine(block.blockNumber());
	}
	else if (m_parse != nullptr)
	{
		// the cookie the line above left, as highlightBlock takes it
		const int previous = block.previous().isValid() ? block.previous().userState() : -1;
		m_parse(previous == -1 ? 0u : static_cast<unsigned>(previous), utf8.constData(),
			static_cast<int>(utf8.size()), &blocks);
	}
	const std::vector<int> map = byteToU16Map(text, static_cast<int>(utf8.size()));
	for (LangServices::TEXTBLOCK &textBlock : blocks)
		textBlock.m_nCharPos = map[qBound(0, textBlock.m_nCharPos, static_cast<int>(utf8.size()))];
	return blocks;
}

void SyntaxHighlighter::applyBlocks(const QString &text, const QByteArray &utf8,
	const std::vector<LangServices::TEXTBLOCK> &blocks)
{
	if (blocks.empty())
		return;
	const std::vector<int> map = byteToU16Map(text, static_cast<int>(utf8.size()));
	for (size_t k = 0; k < blocks.size(); ++k)
	{
		const int colorIndex = blocks[k].m_nColorIndex & ~0xC0000000;
		if (colorIndex <= 0 || colorIndex >= kFormatCount)
			continue;
		const QTextCharFormat &format = m_formats[colorIndex];
		if (format.foreground().style() == Qt::NoBrush)
			continue;
		const int startByte = qBound(0, blocks[k].m_nCharPos, static_cast<int>(utf8.size()));
		const int endByte = k + 1 < blocks.size()
			? qBound(startByte, blocks[k + 1].m_nCharPos, static_cast<int>(utf8.size()))
			: static_cast<int>(utf8.size());
		const int start = map[startByte];
		const int end = map[endByte];
		if (end > start)
			setFormat(start, end - start, format);
	}
}
