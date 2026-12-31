// SPDX-License-Identifier: GPL-3.0-or-later
// Persistent options manager wired into the engine's GetOptionsMgr().
// Values live in QSettings (plist on macOS, INI elsewhere); option names
// like "Settings/IgnoreSpace" map naturally onto QSettings groups.
#include "pch.h"
#include "EngineOptions.h"
#include "ColorSettings.h"
#include "OptionsFont.h"
#include "Settings.h"

#include <algorithm>
#include <mutex>
#include <vector>
#include <QCoreApplication>
#include <QDir>
#include <QFileInfo>
#include <QLocale>
#include <QSettings>
#include <QStandardPaths>
#include <QStringList>
#include <QVariant>
#include <Poco/Environment.h>
#include <cerrno>
#include <signal.h>

#include "DiffWrapper.h"
#include "FilterList.h"
#include "LineFiltersList.h"
#include "SubstitutionFiltersList.h"
#include "SubstitutionList.h"
#include "OptionsMgr.h"
#include "OptionsDef.h"
#include "OptionsEditorSyntax.h"
#include "OptionsProject.h"
#include "Environment.h"
#include "options_global.h"
#include "UnicodeString.h"
#include "charsets.h"
#include "unicoder.h"
#include "stringdiffs.h"
#include "SyntaxParserRegistry.h"
#include "CrystalLineSyntaxParser.h"
#include "TreeSitterParser.h"

namespace
{

QString toKey(const String &name)
{
	return QString::fromUtf8(name.data(), static_cast<int>(name.size()));
}

class QSettingsOptionsMgr : public COptionsMgr
{
public:
	// the one with a range too, which resets a saved value out of it
	using COptionsMgr::InitOption;
	int InitOption(const String& name, const varprop::VariantValue& defaultValue) override
	{
		const int result = AddOption(name, defaultValue);
		if (result != COption::OPT_OK)
			return result;
		loadSaved(name, defaultValue);
		return result;
	}
	int InitOption(const String& name, const String& defaultValue) override
	{
		varprop::VariantValue val;
		val.SetString(defaultValue);
		return InitOption(name, val);
	}
	int InitOption(const String& name, const tchar_t *defaultValue) override
	{
		return InitOption(name, String(defaultValue));
	}
	int InitOption(const String& name, int defaultValue, bool serializable = true) override
	{
		varprop::VariantValue val;
		val.SetInt(defaultValue);
		if (!serializable)
			return AddOption(name, val);
		return InitOption(name, val);
	}
	int InitOption(const String& name, bool defaultValue) override
	{
		varprop::VariantValue val;
		val.SetBool(defaultValue);
		return InitOption(name, val);
	}
	int SaveOption(const String& name) override
	{
		const varprop::VariantValue value = Get(name);
		switch (value.GetType())
		{
		case varprop::VT_STRING:
			m_settings.setValue(toKey(name), QString::fromStdString(value.GetString()));
			break;
		case varprop::VT_INT:
			m_settings.setValue(toKey(name), value.GetInt());
			break;
		case varprop::VT_BOOL:
			m_settings.setValue(toKey(name), value.GetBool());
			break;
		default:
			return COption::OPT_UNKNOWN_TYPE;
		}
		return COption::OPT_OK;
	}
	int SaveOption(const String& name, const varprop::VariantValue& value) override
	{
		const int result = Set(name, value);
		return result == COption::OPT_OK ? SaveOption(name) : result;
	}
	int SaveOption(const String& name, const String& value) override
	{
		varprop::VariantValue val;
		val.SetString(value);
		return SaveOption(name, val);
	}
	int SaveOption(const String& name, const tchar_t *value) override
	{
		return SaveOption(name, String(value));
	}
	int SaveOption(const String& name, int value) override
	{
		varprop::VariantValue val;
		val.SetInt(value);
		return SaveOption(name, val);
	}
	int SaveOption(const String& name, bool value) override
	{
		varprop::VariantValue val;
		val.SetBool(value);
		return SaveOption(name, val);
	}
	int RemoveOption(const String& name) override
	{
		// like CRegOptionsMgr: the saved value goes too
		const int result = COptionsMgr::RemoveOption(name);
		m_settings.remove(toKey(name));
		return result;
	}
	int FlushOptions() override
	{
		m_settings.sync();
		return COption::OPT_OK;
	}
	/** CIniOptionsMgr::ReadStoredSection: the string values the storage
	    has under a section, after this process's own writes. */
	std::map<String, String> ReadStoredSection(const String& section) override
	{
		m_settings.sync();
		std::map<String, String> values;
		m_settings.beginGroup(toKey(section));
		for (const QString &key : m_settings.childKeys())
		{
			const QVariant value = m_settings.value(key);
			if (value.typeId() == QMetaType::QString)
				values.emplace(key.toStdString(), value.toString().toStdString());
		}
		m_settings.endGroup();
		return values;
	}
	void SetSerializing(bool serializing = true) override { (void)serializing; }

private:
	void loadSaved(const String &name, const varprop::VariantValue &defaultValue)
	{
		const QString key = toKey(name);
		if (!m_settings.contains(key))
			return;
		const QVariant saved = m_settings.value(key);
		varprop::VariantValue value(defaultValue);
		switch (defaultValue.GetType())
		{
		case varprop::VT_STRING:
			value.SetString(saved.toString().toStdString());
			break;
		case varprop::VT_INT:
			value.SetInt(saved.toInt());
			break;
		case varprop::VT_BOOL:
			value.SetBool(saved.toBool());
			break;
		default:
			return;
		}
		Set(name, value);
	}

	QSettings m_settings;
};

/** theApp.m_pLineFilters and theApp.m_pSubstitutionFiltersList, with the
    line filters' switch. A folder comparison reads them from its worker
    thread, hence the lock. */
struct FilterStore
{
	std::mutex mutex;
	bool lineFiltersEnabled = false;
	LineFiltersList lineFilters;
	SubstitutionFiltersList substitutionFilters;
};

FilterStore &filterStore()
{
	static FilterStore store;
	return store;
}

/** LibreMerge up to 0.9.7 kept its line filters in one "LineFilters/List"
    value, each entry "1\t<expression>" or "0\t<expression>", with no
    switch for them all: the ticked ones applied. Move them to WinMerge's
    layout once, switched on so that they keep applying. */
void migrateLineFilters()
{
	QSettings settings;
	const QString oldKey = QStringLiteral("LineFilters/List");
	if (!settings.contains(oldKey))
		return;
	const QStringList entries = settings.value(oldKey).toStringList();
	settings.remove(oldKey);
	if (entries.isEmpty() || settings.contains(QStringLiteral("LineFilters/Values")))
		return;
	settings.setValue(QStringLiteral("LineFilters/Values"), static_cast<int>(entries.size()));
	for (int i = 0; i < entries.size(); ++i)
	{
		const QString number = QString::number(i).rightJustified(2, QLatin1Char('0'));
		settings.setValue(QStringLiteral("LineFilters/Filter") + number, entries.at(i).mid(2));
		settings.setValue(QStringLiteral("LineFilters/Enabled") + number,
			entries.at(i).startsWith(QStringLiteral("1\t")) ? 1 : 0);
	}
	settings.setValue(toKey(OPT_LINEFILTER_ENABLED), true);
}

/** LibreMerge up to 1.6 kept the file comparisons' backup switch, the
    only one of the Backup Files page it had, as "Backup/FileCompare".
    WinMerge's Backup/EnableFile takes it over, once. */
void migrateBackupSwitch()
{
	QSettings settings;
	const QString oldKey = QStringLiteral("Backup/FileCompare");
	if (!settings.contains(oldKey))
		return;
	if (!settings.contains(toKey(OPT_BACKUP_FILECMP)))
		settings.setValue(toKey(OPT_BACKUP_FILECMP), settings.value(oldKey).toBool());
	settings.remove(oldKey);
}

void loadFilters(COptionsMgr *options)
{
	migrateLineFilters();
	options->InitOption(OPT_LINEFILTER_ENABLED, false);
	options->InitOption(OPT_SUBSTITUTION_FILTERS_ENABLED, false);
	FilterStore &store = filterStore();
	const std::lock_guard<std::mutex> lock(store.mutex);
	store.lineFiltersEnabled = options->GetBool(OPT_LINEFILTER_ENABLED);
	store.lineFilters.Initialize(options);
	store.substitutionFilters.Initialize(options);
}

/** OptionsInit's OPT_CP_DETECT by the user's language: valid UTF-8 reads
    as UTF-8 and HTML/XML/.rc files by their declared charset; in the CJK
    languages, the detector guesses the others among their encodings. */
int defaultCodepageDetection()
{
	const QLocale locale = QLocale::system();
	switch (locale.language())
	{
	case QLocale::Japanese:
		return (50932 << 16) | 3;
	case QLocale::Korean:
		return (50949 << 16) | 3;
	case QLocale::Chinese:
		return locale.script() == QLocale::TraditionalHanScript
			? (50950 << 16) | 3 : (50936 << 16) | 3;
	default:
		return (50001 << 16) | 1;
	}
}

/** Windows' ANSI codepage of a language (LOCALE_IDEFAULTANSICODEPAGE),
    0 for those written in Unicode only. */
int ansiCodepage(const QLocale &locale)
{
	switch (locale.language())
	{
	case QLocale::Thai:
		return 874;
	case QLocale::Japanese:
		return 932;
	case QLocale::Korean:
		return 949;
	case QLocale::Chinese:
		return locale.script() == QLocale::TraditionalHanScript ? 950 : 936;
	case QLocale::Albanian: case QLocale::Croatian: case QLocale::Czech:
	case QLocale::Hungarian: case QLocale::Polish: case QLocale::Romanian:
	case QLocale::Slovak: case QLocale::Slovenian: case QLocale::Bosnian:
		return 1250;
	case QLocale::Serbian:
		return locale.script() == QLocale::LatinScript ? 1250 : 1251;
	case QLocale::Belarusian: case QLocale::Bulgarian: case QLocale::Kazakh:
	case QLocale::Kyrgyz: case QLocale::Macedonian: case QLocale::Mongolian:
	case QLocale::Russian: case QLocale::Tatar: case QLocale::Ukrainian:
		return 1251;
	case QLocale::Greek:
		return 1253;
	case QLocale::Azerbaijani: case QLocale::Turkish: case QLocale::Uzbek:
		return 1254;
	case QLocale::Hebrew:
		return 1255;
	case QLocale::Arabic: case QLocale::Persian: case QLocale::Urdu:
		return 1256;
	case QLocale::Estonian: case QLocale::Latvian: case QLocale::Lithuanian:
		return 1257;
	case QLocale::Vietnamese:
		return 1258;
	case QLocale::Armenian: case QLocale::Georgian: case QLocale::Hindi:
	case QLocale::Bengali: case QLocale::Tamil: case QLocale::Telugu:
	case QLocale::Marathi: case QLocale::Gujarati: case QLocale::Kannada:
	case QLocale::Malayalam: case QLocale::Punjabi: case QLocale::Nepali:
		return 0;
	default:
		return 1252;
	}
}

QString &interfaceLanguage()
{
	static QString language = QStringLiteral("en");
	return language;
}

} // namespace

namespace lm
{

void installEngineOptions()
{
	static QSettingsOptionsMgr options;
	SetOptionsMgr(&options);
	strdiff::Init(); // word-diff break characters

	// comparison option defaults (persisted values override these)
	options.InitOption(OPT_CMP_IGNORE_WHITESPACE, 0);
	options.InitOption(OPT_CMP_IGNORE_BLANKLINES, false);
	options.InitOption(OPT_CMP_IGNORE_CASE, false);
	options.InitOption(OPT_CMP_IGNORE_NUMBERS, false);
	options.InitOption(OPT_CMP_IGNORE_EOL, false);
	options.InitOption(OPT_CMP_IGNORE_CODEPAGE, false);
	options.InitOption(OPT_CMP_FILTER_COMMENTLINES, false);
	options.InitOption(OPT_CMP_IGNORE_MISSING_TRAILING_EOL, false);
	options.InitOption(OPT_CMP_IGNORE_LINE_BREAKS, false);
	options.InitOption(OPT_CMP_COMPLETELY_BLANK_OUT_IGNORED_CHANGES, false);
	options.InitOption(OPT_CMP_DIFF_ALGORITHM, 0);
	options.InitOption(OPT_CMP_INDENT_HEURISTIC, true); // upstream default
	options.InitOption(OPT_CMP_MOVED_BLOCKS, false);    // upstream default
	options.InitOption(OPT_CMP_METHOD, static_cast<int>(CMP_CONTENT));
	options.InitOption(OPT_CMP_INCLUDE_SUBDIRS, true);
	// the rest of WinMerge's Compare > Folder page, with OptionsInit's
	// defaults and ranges: the limits are in bytes, and the CPU cores
	// count from the processor count when not above zero
	options.InitOption(OPT_DIRVIEW_EXPAND_SUBDIRS, 0, 0, 3);
	options.InitOption(OPT_IGNORE_SMALL_FILETIME, false);
	options.InitOption(OPT_CMP_STOP_AFTER_FIRST, false);
	options.InitOption(OPT_CMP_QUICK_LIMIT, 4 * 1024 * 1024);
	options.InitOption(OPT_CMP_BINARY_LIMIT, 64 * 1024 * 1024);
	const int defaultCompareThreads = Poco::Environment::processorCount() < 5 ? -1 : 4;
	options.InitOption(OPT_CMP_COMPARE_THREADS, defaultCompareThreads, -128, 128);
	options.InitOption(OPT_CMP_WALK_UNIQUE_DIRS, true);
	options.InitOption(OPT_CMP_IGNORE_REPARSE_POINTS, false);
	options.InitOption(OPT_CMP_ADDITIONAL_CONDITION, String());
	options.InitOption(OPT_CMP_RENAME_MOVE_DETECTION, 0);
	options.InitOption(OPT_CMP_RENAME_MOVE_KEY, String());
	options.InitOption(OPT_CMP_RENAME_MOVE_MERGE_MODE, 0);
	// WinMerge's Codepage page: how the files that are not Unicode read,
	// in the system's codepage (UTF-8 here) by default, and how a file's
	// encoding is guessed
	charsets_init();
	options.InitOption(OPT_CP_DEFAULT_MODE, 0);
	options.InitOption(OPT_CP_DEFAULT_CUSTOM, static_cast<int>(GetACP()));
	options.InitOption(OPT_CP_DETECT, defaultCodepageDetection());
	updateCodepageModule();
	// plugins are on, WinMerge's default: there is no setting for them
	// here, and the line expressions of a prediffer (a table's "Ignore
	// This Column") run as upstream runs them, when they are
	options.InitOption(OPT_PLUGINS_ENABLED, true);
	loadFilters(&options);
	// WinMerge's Archive Support page: archives open as folders, picked
	// by their extension
	options.InitOption(OPT_ARCHIVE_ENABLE, true);
	options.InitOption(OPT_ARCHIVE_PROBETYPE, false);
	// the Project page: what a project file brings in as it opens or loads
	// and what saving one keeps, all of it by default; and the folder its
	// file dialogs start in (OptionsInit)
	Options::Project::Init(&options);
	options.InitOption(OPT_PROJECTS_PATH, String());
	// the System page: the Trash, the external editor (the platform's
	// default text editor for upstream's Notepad), where user data goes,
	// the filter folder and the temp folder (OptionsInit)
	options.InitOption(OPT_USE_RECYCLE_BIN, true);
	options.InitOption(OPT_EXT_EDITOR_CMD, defaultExternalEditor().toStdString());
	options.InitOption(OPT_USERDATA_LOCATION, 0);
	options.InitOption(OPT_FILTER_USERPATH, String());
	options.InitOption(OPT_USE_SYSTEM_TEMP_PATH, true);
	options.InitOption(OPT_CUSTOM_TEMP_PATH, String());
	// the Backup Files page: backups of what a file comparison saves over
	// and none of what a folder comparison copies over, in the file's own
	// folder, named with .bak (OptionsInit)
	migrateBackupSwitch();
	options.InitOption(OPT_BACKUP_FOLDERCMP, false);
	options.InitOption(OPT_BACKUP_FILECMP, true);
	options.InitOption(OPT_BACKUP_LOCATION, 0, 0, 1);
	options.InitOption(OPT_BACKUP_GLOBALFOLDER, String());
	options.InitOption(OPT_BACKUP_ADD_BAK, true);
	options.InitOption(OPT_BACKUP_ADD_TIME, false);

	// Tools > Generate Patch's dialog (OptionsInit). The style is
	// diffutils' number, HTML's 8: upstream's range of 0 to 3 put HTML back
	// to Normal at every start, which the dialog's own check keeps from
	// meaning to
	options.InitOption(OPT_PATCHCREATOR_PATCH_STYLE, 0);
	options.InitOption(OPT_PATCHCREATOR_CONTEXT_LINES, 0);
	options.InitOption(OPT_PATCHCREATOR_OPEN_TO_EDITOR, false);
	options.InitOption(OPT_PATCHCREATOR_INCLUDE_CMD_LINE, false);
	options.InitOption(OPT_PATCHCREATOR_COPY_TO_CLIPBOARD, false);
	options.InitOption(OPT_PATCHCREATOR_APPEND_FILE, false);
	// Tools > Generate Report's (the folder and the file comparison's)
	options.InitOption(OPT_REPORTFILES_REPORTTYPE, 0, 0, 3);
	options.InitOption(OPT_REPORTFILES_COPYTOCLIPBOARD, false);
	options.InitOption(OPT_REPORTFILES_OPENREPORTFILE, false);
	options.InitOption(OPT_REPORTFILES_INCLUDEFILECMPREPORT, false);
	options.InitOption(OPT_REPORTFILES_INCLUDEALLIMAGEPAGES, true);
	// WinMerge's Editor page: the highlighting, and the parsers it takes
	options.InitOption(OPT_SYNTAX_HIGHLIGHT, true);
	options.InitOption(OPT_SYNTAX_HIGHLIGHT_MODE, 1);
	// its Syntax page: the extensions of each file type, the built-in
	// ones the defaults, the saved ones handed to the type lookup
	// (OptionsInit: Options::EditorSyntax::Init)
	Options::EditorSyntax::Init(&options);
	// its original EOL, and its tabs
	options.InitOption(OPT_ALLOW_MIXED_EOL, false);
	options.InitOption(OPT_TAB_SIZE, 4, 0, 64);
	options.InitOption(OPT_TAB_TYPE, 0, 0, 1); // 0 means tabs inserted
	// and LibreMerge's own: the auto-indent's brackets, as upstream's
	options.InitOption(kOptAutoIndentBrackets, true);
	// its Compare/Merge page: the rescan after edits, what a copy with
	// text selected takes in (3, by character), and how differences
	// inside the lines show (character or word level, and what ends a
	// word, which the word diffs take from strdiff::SetBreakChars)
	options.InitOption(OPT_AUTOMATIC_RESCAN, false);
	// what the View menu's View Whitespace and View EOL leave
	options.InitOption(OPT_VIEW_WHITESPACE, false);
	options.InitOption(OPT_VIEW_EOL, false);
	// and Wrap Lines, for text and for tables apart
	options.InitOption(OPT_WORDWRAP, false);
	options.InitOption(OPT_WORDWRAP_TABLE, false);
	// Select Font's two fonts and the text's zoom, the size LibreMerge
	// kept before turned into the zoom first (Options::Font::Init)
	migrateZoomSetting();
	initFontOptions();
	options.InitOption(OPT_COPY_GRANULARITY, 3);
	options.InitOption(OPT_WORDDIFF_HIGHLIGHT, true);
	options.InitOption(OPT_BREAK_ON_WORDS, false);
	options.InitOption(OPT_BREAK_TYPE, 1, 0, 1);
	options.InitOption(OPT_BREAK_SEPARATORS, _T(".,:;?[](){}<=>`'!\"#$%&^~\\|@+-*/"));
	updateBreakChars();
	// the Colors pages' options, and the colors of the mode in effect
	initColorOptions();
	TreeSitterRegistry::Instance().Initialize(treeSitterGrammarsDir().toStdString());
	initSyntaxParserFactories();
}

void initSyntaxParserFactories()
{
	// CMergeApp::InitSyntaxParserFactories: "Ignore comment differences"
	// and the highlighting ask this registry for a parser of the file's
	// language, in file and folder comparisons alike; it holds the
	// built-in parsers and Tree-sitter's in the order of the highlight
	// mode ("Built-in first" by default: the built-in parsers, then
	// Tree-sitter's for the languages they lack)
	auto &registry = LangServices::SyntaxParserRegistry::GetInstance();
	LangServices::ISyntaxParserFactory *crystal = &CrystalLineSyntaxParserFactory::GetInstance();
	LangServices::ISyntaxParserFactory *treeSitter = &TreeSitterSyntaxParserFactory::GetInstance();
	registry.UnregisterFactory(crystal);
	registry.UnregisterFactory(treeSitter);

	const std::vector<LangServices::ISyntaxParserFactory *> modes[4] = {
		{ crystal },              // Built-in only
		{ crystal, treeSitter },  // Built-in first
		{ treeSitter, crystal },  // Tree-sitter first
		{ treeSitter },           // Tree-sitter only
	};
	int mode = GetOptionsMgr()->GetInt(OPT_SYNTAX_HIGHLIGHT_MODE);
	if (mode < 0 || mode >= 4)
		mode = 3;
	for (LangServices::ISyntaxParserFactory *factory : modes[mode])
		registry.RegisterFactory(factory);
}

void setSyntaxHighlightForTest(bool on, int mode)
{
	if (COptionsMgr *mgr = GetOptionsMgr())
	{
		mgr->Set(OPT_SYNTAX_HIGHLIGHT, on);
		mgr->Set(OPT_SYNTAX_HIGHLIGHT_MODE, mode);
	}
	initSyntaxParserFactories();
}

void updateBreakChars()
{
	if (COptionsMgr *mgr = GetOptionsMgr())
		strdiff::SetBreakChars(mgr->GetString(OPT_BREAK_SEPARATORS).c_str());
}

bool viewLineDifferences()
{
	COptionsMgr *mgr = GetOptionsMgr();
	return mgr == nullptr || mgr->GetBool(OPT_WORDDIFF_HIGHLIGHT);
}

int tabSize()
{
	// the page keeps it within 1 to 64 (PropEditor); a 0 left in the
	// settings would divide by zero where the tab stops are worked out
	COptionsMgr *mgr = GetOptionsMgr();
	return mgr != nullptr ? std::clamp(mgr->GetInt(OPT_TAB_SIZE), 1, 64) : 4;
}

bool insertTabs()
{
	COptionsMgr *mgr = GetOptionsMgr();
	return mgr == nullptr || mgr->GetInt(OPT_TAB_TYPE) == 0;
}

bool allowMixedEol()
{
	COptionsMgr *mgr = GetOptionsMgr();
	return mgr != nullptr && mgr->GetBool(OPT_ALLOW_MIXED_EOL);
}

void setAllowMixedEolForTest(bool on)
{
	if (COptionsMgr *mgr = GetOptionsMgr())
		mgr->Set(OPT_ALLOW_MIXED_EOL, on);
}

void setTabsForTest(int tabSize, bool insertTabs)
{
	if (COptionsMgr *mgr = GetOptionsMgr())
	{
		mgr->Set(OPT_TAB_SIZE, tabSize);
		mgr->Set(OPT_TAB_TYPE, insertTabs ? 0 : 1);
	}
}

bool autoIndentBrackets()
{
	COptionsMgr *mgr = GetOptionsMgr();
	return mgr == nullptr || mgr->GetBool(kOptAutoIndentBrackets);
}

void setAutoIndentBracketsForTest(bool on)
{
	if (COptionsMgr *mgr = GetOptionsMgr())
		mgr->Set(kOptAutoIndentBrackets, on);
}

void setInterfaceLanguage(const QString &language)
{
	interfaceLanguage() = language;
}

void updateDefaultCodepage(int mode, int customCodepage)
{
	// CMergeApp::UpdateDefaultCodepage
	switch (mode)
	{
	case 1:
		ucr::setDefaultCodepage(ansiCodepage(QLocale(interfaceLanguage())));
		break;
	case 2:
		ucr::setDefaultCodepage(customCodepage);
		break;
	default:
		ucr::setDefaultCodepage(static_cast<int>(GetACP()));
		break;
	}
}

void updateCodepageModule()
{
	if (COptionsMgr *mgr = GetOptionsMgr())
		updateDefaultCodepage(mgr->GetInt(OPT_CP_DEFAULT_MODE),
			mgr->GetInt(OPT_CP_DEFAULT_CUSTOM));
}

int codepageDetection()
{
	COptionsMgr *mgr = GetOptionsMgr();
	return mgr != nullptr ? mgr->GetInt(OPT_CP_DETECT) : (50001 << 16) | 1;
}

QString treeSitterGrammarsDir()
{
	// the binary's own folder (see sharedFiltersDir)
	const QDir appDir(QFileInfo(QCoreApplication::applicationFilePath()).canonicalPath());
#ifdef Q_OS_MACOS
	// the bundle's Contents/Resources/TreeSitterGrammars
	const QStringList candidates = {
		appDir.filePath(QStringLiteral("../Resources/TreeSitterGrammars")) };
#else
	// installed (or inside the AppImage), then next to a build's binary
	const QStringList candidates = {
		appDir.filePath(QStringLiteral(LM_TREE_SITTER_RELDIR)),
		appDir.filePath(QStringLiteral("TreeSitterGrammars")),
	};
#endif
	for (const QString &candidate : candidates)
		if (QFileInfo(candidate).isDir())
			return QDir::cleanPath(candidate);
	return QDir::cleanPath(candidates.first());
}

int currentCompareMethod()
{
	COptionsMgr *mgr = GetOptionsMgr();
	const int method = mgr != nullptr ? mgr->GetInt(OPT_CMP_METHOD) : CMP_CONTENT;
	return method >= CMP_CONTENT && method <= CMP_EXISTENCE ? method : CMP_CONTENT;
}

void saveCompareMethod(int method)
{
	if (COptionsMgr *mgr = GetOptionsMgr())
	{
		mgr->SaveOption(OPT_CMP_METHOD, method);
		mgr->FlushOptions();
	}
}

QString compareMethodName(int method)
{
	switch (method)
	{
	case CMP_QUICK_CONTENT: return QObject::tr("Quick Contents");
	case CMP_BINARY_CONTENT: return QObject::tr("Binary Contents");
	case CMP_DATE: return QObject::tr("Modified Date");
	case CMP_DATE_SIZE: return QObject::tr("Modified Date and Size");
	case CMP_SIZE: return QObject::tr("Size");
	case CMP_EXISTENCE: return QObject::tr("Existence");
	default: return QObject::tr("Full Contents");
	}
}

void setCompareMethodForTest(int method)
{
	useCompareMethod(method);
}

bool includeSubfolders()
{
	COptionsMgr *mgr = GetOptionsMgr();
	return mgr == nullptr || mgr->GetBool(OPT_CMP_INCLUDE_SUBDIRS);
}

void saveIncludeSubfolders(bool include)
{
	if (COptionsMgr *mgr = GetOptionsMgr())
	{
		mgr->SaveOption(OPT_CMP_INCLUDE_SUBDIRS, include);
		mgr->FlushOptions();
	}
}

void useCompareMethod(int method)
{
	if (COptionsMgr *mgr = GetOptionsMgr())
		mgr->Set(OPT_CMP_METHOD, method);
}

bool useRecycleBin()
{
	COptionsMgr *mgr = GetOptionsMgr();
	return mgr == nullptr || mgr->GetBool(OPT_USE_RECYCLE_BIN);
}

void migrateBackupSwitchForTest()
{
	migrateBackupSwitch();
}

QString defaultExternalEditor()
{
#ifdef Q_OS_MACOS
	// the default text editor (TextEdit unless another was picked)
	return QStringLiteral("/usr/bin/open -t");
#else
	return QStringLiteral("xdg-open");
#endif
}

namespace
{

// upstream's TempFolderPrefix ("WinMerge_TEMP_"), named for this one
const QString kTempFolderPrefix = QStringLiteral("LibreMerge_TEMP_");

/** The temp folders this run made, the one in use last. */
QStringList &tempFolders()
{
	static QStringList folders;
	return folders;
}

} // namespace

void setupTempPath()
{
	COptionsMgr *mgr = GetOptionsMgr();
	QString base = QDir::tempPath();
	if (mgr != nullptr && !mgr->GetBool(OPT_USE_SYSTEM_TEMP_PATH))
	{
		// a custom folder that is not given, or cannot be made, leaves the
		// system's (upstream would make a relative folder of nothing)
		const QString custom = QString::fromStdString(mgr->GetString(OPT_CUSTOM_TEMP_PATH)).trimmed();
		if (!custom.isEmpty() && QDir().mkpath(custom))
			base = custom;
	}
	const QString folder = QDir::cleanPath(QDir(base).filePath(
		kTempFolderPrefix + QString::number(QCoreApplication::applicationPid())));
	QDir().mkpath(folder);
	env::SetTemporaryPath(QDir::toNativeSeparators(folder).toStdString());
	tempFolders().removeAll(folder);
	tempFolders().append(folder);
}

QString tempPath()
{
	return tempFolders().isEmpty() ? QDir::tempPath() : tempFolders().last();
}

void cleanupTempPath()
{
	QStringList parents;
	for (const QString &folder : tempFolders())
	{
		QDir(folder).removeRecursively();
		parents.append(QFileInfo(folder).absolutePath());
	}
	tempFolders().clear();
	// what runs that ended without it left behind (CleanupWMtemp: a run
	// whose process is gone)
	parents.removeDuplicates();
	for (const QString &parent : parents)
	{
		const QFileInfoList left = QDir(parent).entryInfoList(
			{ kTempFolderPrefix + QLatin1Char('*') }, QDir::Dirs | QDir::NoDotAndDotDot);
		for (const QFileInfo &folder : left)
		{
			bool number = false;
			const qint64 pid = folder.fileName().mid(kTempFolderPrefix.size()).toLongLong(&number);
			if (number && pid > 0 && kill(static_cast<pid_t>(pid), 0) != 0 && errno != EPERM)
				QDir(folder.absoluteFilePath()).removeRecursively();
		}
	}
}

int userDataLocation()
{
	COptionsMgr *mgr = GetOptionsMgr();
	return mgr != nullptr ? mgr->GetInt(OPT_USERDATA_LOCATION) : 0;
}

QString userDataFolder(const QString &name, int location)
{
	if (location == 1)
		// upstream's Documents\WinMerge\<name>
		return QDir::cleanPath(QStandardPaths::writableLocation(QStandardPaths::DocumentsLocation)
			+ QLatin1Char('/') + QCoreApplication::organizationName() + QLatin1Char('/') + name);
	// the application's own data folder, as each kind of data has had it
	if (name == QLatin1String("Filters"))
	{
		// next to the settings: ~/Library/Application Support/LibreMerge
		// on macOS, ~/.config/LibreMerge elsewhere
#ifdef Q_OS_MACOS
		const QString base = QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation);
#else
		const QString base = QStandardPaths::writableLocation(QStandardPaths::GenericConfigLocation);
#endif
		return QDir::cleanPath(base + QLatin1Char('/') + QCoreApplication::organizationName()
			+ QLatin1Char('/') + name);
	}
	return QDir::cleanPath(QStandardPaths::writableLocation(QStandardPaths::AppDataLocation)
		+ QLatin1Char('/') + name);
}

QStringList useOptions(const QList<std::pair<QString, QString>> &options)
{
	QStringList unknown;
	COptionsMgr *mgr = GetOptionsMgr();
	if (mgr == nullptr)
		return unknown;
	for (const auto &[name, value] : options)
	{
		const String key = name.toStdString();
		if (mgr->Set(key, value.toStdString()) != COption::OPT_NOTFOUND)
			continue;
		const String longName = mgr->ExpandShortName(key);
		if (!longName.empty())
			mgr->Set(longName, value.toStdString());
		// the options LibreMerge keeps itself, by WinMerge's names
		else if (!useSetting(name, value))
			unknown.append(name);
	}
	return unknown;
}

DIFFOPTIONS currentDiffOptions()
{
	COptionsMgr *mgr = GetOptionsMgr();
	DIFFOPTIONS options{};
	if (mgr == nullptr)
		return options;
	options.nIgnoreWhitespace = mgr->GetInt(OPT_CMP_IGNORE_WHITESPACE);
	options.bIgnoreBlankLines = mgr->GetBool(OPT_CMP_IGNORE_BLANKLINES);
	options.bIgnoreCase = mgr->GetBool(OPT_CMP_IGNORE_CASE);
	options.bIgnoreNumbers = mgr->GetBool(OPT_CMP_IGNORE_NUMBERS);
	options.bIgnoreEol = mgr->GetBool(OPT_CMP_IGNORE_EOL);
	options.nDiffAlgorithm = mgr->GetInt(OPT_CMP_DIFF_ALGORITHM);
	options.bIndentHeuristic = mgr->GetBool(OPT_CMP_INDENT_HEURISTIC);
	// the engine's post-filter turns these differences into ignored
	// (trivial) ones, or drops them when asked to unhighlight completely
	options.bFilterCommentsLines = mgr->GetBool(OPT_CMP_FILTER_COMMENTLINES);
	options.bIgnoreMissingTrailingEol = mgr->GetBool(OPT_CMP_IGNORE_MISSING_TRAILING_EOL);
	options.bIgnoreLineBreaks = mgr->GetBool(OPT_CMP_IGNORE_LINE_BREAKS);
	options.bCompletelyBlankOutIgnoredChanges =
		mgr->GetBool(OPT_CMP_COMPLETELY_BLANK_OUT_IGNORED_CHANGES);
	return options;
}

bool ignoreCodepageDifferences()
{
	COptionsMgr *mgr = GetOptionsMgr();
	return mgr != nullptr && mgr->GetBool(OPT_CMP_IGNORE_CODEPAGE);
}

std::shared_ptr<FilterList> currentLineFilters()
{
	// CDirDoc::LoadLineFilterList; the same as CMergeDoc::Rescan's
	// "enabled ? MakeFilterList() : nullptr" to the engine
	FilterStore &store = filterStore();
	const std::lock_guard<std::mutex> lock(store.mutex);
	if (!store.lineFiltersEnabled)
		return nullptr;
	std::shared_ptr<FilterList> filters = store.lineFilters.MakeFilterList(false);
	return filters != nullptr && filters->HasRegExps() ? filters : nullptr;
}

std::shared_ptr<SubstitutionList> currentSubstitutionFilters()
{
	// CDirDoc::LoadSubstitutionFiltersList
	FilterStore &store = filterStore();
	const std::lock_guard<std::mutex> lock(store.mutex);
	if (!store.substitutionFilters.GetEnabled() || store.substitutionFilters.GetCount() == 0)
		return nullptr;
	return store.substitutionFilters.MakeSubstitutionList();
}

bool lineFiltersEnabled()
{
	FilterStore &store = filterStore();
	const std::lock_guard<std::mutex> lock(store.mutex);
	return store.lineFiltersEnabled;
}

void copyLineFilters(LineFiltersList *into)
{
	FilterStore &store = filterStore();
	const std::lock_guard<std::mutex> lock(store.mutex);
	into->CloneFrom(&store.lineFilters);
}

void copySubstitutionFilters(SubstitutionFiltersList *into)
{
	FilterStore &store = filterStore();
	const std::lock_guard<std::mutex> lock(store.mutex);
	into->CloneFrom(&store.substitutionFilters);
}

void saveLineFilters(bool enabled, const LineFiltersList &list)
{
	COptionsMgr *mgr = GetOptionsMgr();
	if (mgr == nullptr)
		return;
	FilterStore &store = filterStore();
	const std::lock_guard<std::mutex> lock(store.mutex);
	mgr->SaveOption(OPT_LINEFILTER_ENABLED, enabled);
	store.lineFiltersEnabled = enabled;
	store.lineFilters.CloneFrom(&list);
	store.lineFilters.SaveFilters();
	mgr->FlushOptions();
}

void saveSubstitutionFilters(const SubstitutionFiltersList &list)
{
	COptionsMgr *mgr = GetOptionsMgr();
	if (mgr == nullptr)
		return;
	FilterStore &store = filterStore();
	const std::lock_guard<std::mutex> lock(store.mutex);
	store.substitutionFilters.CloneFrom(&list);
	store.substitutionFilters.SaveFilters();
	mgr->FlushOptions();
}

void reloadFilters()
{
	if (COptionsMgr *mgr = GetOptionsMgr())
		loadFilters(mgr);
}

void setCompareOptionsForTest(int ignoreWhitespace)
{
	COptionsMgr *mgr = GetOptionsMgr();
	if (mgr == nullptr)
		return;
	// Set, not SaveOption: nothing reaches QSettings
	mgr->Set(OPT_CMP_IGNORE_WHITESPACE, ignoreWhitespace);
	mgr->Set(OPT_CMP_IGNORE_BLANKLINES, false);
	mgr->Set(OPT_CMP_IGNORE_CASE, false);
	mgr->Set(OPT_CMP_IGNORE_NUMBERS, false);
	mgr->Set(OPT_CMP_IGNORE_EOL, false);
	mgr->Set(OPT_CMP_IGNORE_CODEPAGE, false);
	mgr->Set(OPT_CMP_FILTER_COMMENTLINES, false);
	mgr->Set(OPT_CMP_IGNORE_MISSING_TRAILING_EOL, false);
	mgr->Set(OPT_CMP_IGNORE_LINE_BREAKS, false);
	mgr->Set(OPT_CMP_COMPLETELY_BLANK_OUT_IGNORED_CHANGES, false);
}

void setCompareFlagForTest(const std::string &option, bool on)
{
	if (COptionsMgr *mgr = GetOptionsMgr())
		mgr->Set(option, on);
}

} // namespace lm
