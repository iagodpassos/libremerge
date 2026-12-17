// SPDX-License-Identifier: GPL-3.0-or-later
#include "pch.h"
#include "OptionsFile.h"

#include <algorithm>
#include <functional>
#include <vector>
#include <QFile>
#include <QSaveFile>
#include <QSettings>
#include <QTemporaryDir>
#include <QVariant>

#include "BinaryFiles.h"
#include "ColorSettings.h"
#include "EngineOptions.h"
#include "FileFilters.h"
#include "ImageFormats.h"
#include "MemoryOptions.h"
#include "OptionsDialog.h"
#include "Settings.h"
#include "TableFiles.h"
#include "Theme.h"

// engine
#include "OptionsDef.h"
#include "OptionsEditorSyntax.h"
#include "OptionsMgr.h"
#include "TextDefinition.h"

namespace lm
{

namespace
{

/** The interface's languages, by the names the Options keep and the
    LANGIDs of WinMerge's translations. */
struct Language
{
	const char *name;
	int langId;
	/** Whether other regions may use this translation. Keep Portugal's
	    Portuguese and Traditional Chinese distinct from the catalogs here. */
	bool otherRegions;
};
const Language kLanguages[] = {
	{ "ca", 0x0403, true },
	{ "de", 0x0407, true },
	{ "en_US", 0x0409, true },
	{ "es", 0x0c0a, true },
	{ "fr", 0x040c, true },
	{ "pt_BR", 0x0416, false },
	{ "zh_CN", 0x0804, false },
};
const QString kLanguageKey = QStringLiteral("Appearance/Language");

const Language *languageByName(const QString &name)
{
	for (const Language &language : kLanguages)
		if (name == QLatin1String(language.name))
			return &language;
	return nullptr;
}

const Language *languageById(int langId)
{
	for (const Language &language : kLanguages)
		if (language.langId == langId)
			return &language;
	// PRIMARYLANGID
	for (const Language &language : kLanguages)
		if (language.otherRegions && (language.langId & 0x3ff) == (langId & 0x3ff))
			return &language;
	return nullptr;
}

/** An option LibreMerge keeps itself: WinMerge's name for it, its value,
    whose type is the option's, the range of a number (OptionsInit) and
    what saves an imported value. */
struct OwnOption
{
	String name;
	QVariant value;
	int minimum = 0;
	int maximum = 0;
	std::function<void(const QVariant &)> save;
};

std::vector<OwnOption> ownOptions()
{
	std::vector<OwnOption> options;
	// the ones of the Options pages, which the command line can set
	const auto add = [&options](const char *name, const QVariant &value,
			int minimum = 0, int maximum = 0) {
		options.push_back({ name, value, minimum, maximum,
			[name](const QVariant &imported) {
				saveSetting(QLatin1String(name), imported);
			} });
	};
	add("Settings/ScrollToFirst", OptionsDialog::scrollToFirstDiff());
	add("Settings/ScrollToFirstInlineDiff", OptionsDialog::scrollToFirstInlineDiff());
	add("Settings/ShowFileDialog", OptionsDialog::showSelectorAtStartup());
	add("Settings/AskClosingMultipleWindows", OptionsDialog::askBeforeClosingMultipleTabs());
	add("Settings/CloseWithEsc", static_cast<int>(OptionsDialog::closeWithEsc()), 0, 3);
	add("Settings/VerifyOpenPaths", OptionsDialog::verifyOpenPaths());
	add("Settings/PreserveFiletimes", OptionsDialog::preserveFileTime());
	add("Settings/CloseWithOK", OptionsDialog::closeSelectorOnCompare());
	add("Settings/AutoCompleteSource", static_cast<int>(OptionsDialog::autoCompleteSource()), 0, 2);
	add("Settings/AutoReloadModifiedFiles",
		static_cast<int>(OptionsDialog::autoReloadModifiedFiles()), 0, 2);
	const TableSettings table = TableSettings::load();
	add("Settings/CSVFilePatterns", table.csvFilePatterns);
	add("Settings/CSVDelimiterCharacter", table.csvDelimiter);
	add("Settings/TSVFilePatterns", table.tsvFilePatterns);
	add("Settings/DSVFilePatterns", table.dsvFilePatterns);
	add("Settings/DSVDelimiterCharacter", table.dsvDelimiter);
	add("Settings/TableAllowNewlinesInQuotes", table.allowNewlinesInQuotes);
	add("Settings/TableQuoteCharacter", table.quote);
	add("Settings/BinaryFilePatterns", binaryFilePatterns());
	add("Settings/ImageFilePatterns", imageFilePatterns());
	add("Settings/EnableImageCompareInFolderCompare", imageCompareInFolderCompare());

	// the ones of the menus, with WinMerge's defaults
	const auto addKept = [&options](const String &name, const char *key,
			const QVariant &defaultValue, int minimum = 0, int maximum = 0) {
		const QString settingsKey = QLatin1String(key);
		QVariant value = QSettings().value(settingsKey, defaultValue);
		if (!value.convert(defaultValue.metaType()))
			value = defaultValue;
		options.push_back({ name, value, minimum, maximum,
			[settingsKey](const QVariant &imported) {
				QSettings().setValue(settingsKey, imported);
			} });
	};
	addKept(OPT_TREE_MODE, "FolderCompare/TreeView", true);
	addKept(OPT_LOCBAR_MOVECURSOR_ONCLICK, "Settings/LocBarMoveCursorOnClick", true);
	addKept(OPT_CMP_IMG_SHOWDIFFERENCES, "ImageCompare/ShowDifferences", true);
	addKept(OPT_CMP_IMG_BLINKDIFFERENCES, "ImageCompare/BlinkDifferences", false);
	addKept(OPT_CMP_IMG_OVERLAYMODE, "ImageCompare/OverlayMode", 0, 0, 3);
	addKept(OPT_CMP_IMG_OVERLAYALPHA, "ImageCompare/OverlayAlpha", 30, 0, 100);
	addKept(OPT_CMP_IMG_DRAGGING_MODE, "ImageCompare/DraggingMode", 1, 0, 5);
	addKept(OPT_CMP_IMG_ZOOM, "ImageCompare/Zoom", 1000, 1, 8000);
	addKept(OPT_CMP_IMG_DIFFBLOCKSIZE, "ImageCompare/DiffBlockSize", 8, 0, 64);
	addKept(OPT_CMP_IMG_DIFFCOLORALPHA, "ImageCompare/DiffColorAlpha", 70, 0, 100);
	addKept(OPT_CMP_IMG_THRESHOLD, "ImageCompare/ColorDistanceThreshold", 0, 0, 442 * 1000);
	addKept(OPT_CMP_IMG_INSERTIONDELETIONDETECTION_MODE,
		"ImageCompare/InsertionDeletionDetectionMode", 0, 0, 2);
	addKept(OPT_CMP_IMG_VECTOR_IMAGE_ZOOM_RATIO, "ImageCompare/VectorImageZoomRatio",
		1000, 1, 8000);

	// Colors > Color Schemes' mode, as WinMerge numbers it: light, dark,
	// then following the system
	const ThemeMode mode = Theme::instance()->mode();
	options.push_back({ OPT_COLOR_MODE,
		mode == ThemeMode::Light ? 0 : mode == ThemeMode::Dark ? 1 : 2, 0, 2,
		[](const QVariant &imported) {
			Theme::instance()->setMode(imported.toInt() == 0 ? ThemeMode::Light
				: imported.toInt() == 1 ? ThemeMode::Dark : ThemeMode::System);
		} });
	return options;
}

void initOption(MemoryOptions *options, const String &name, const QVariant &value)
{
	switch (value.typeId())
	{
	case QMetaType::Bool:
		options->InitOption(name, value.toBool());
		break;
	case QMetaType::Int:
		options->InitOption(name, value.toInt());
		break;
	default:
		options->InitOption(name, value.toString().toStdString());
		break;
	}
}

QVariant optionValue(const MemoryOptions &options, const String &name)
{
	const varprop::VariantValue value = options.Get(name);
	switch (value.GetType())
	{
	case varprop::VT_BOOL: return value.GetBool();
	case varprop::VT_INT: return value.GetInt();
	default: return QString::fromStdString(value.GetString());
	}
}

/** The options LibreMerge keeps itself that a file has. */
void importOwnOptions(const QString &path)
{
	const std::vector<OwnOption> own = ownOptions();
	MemoryOptions options;
	for (const OwnOption &option : own)
		initOption(&options, option.name, option.value);
	// "System default" is LibreMerge's own, and so is the key that tells
	// it; a file of WinMerge's has the LANGID only
	const String languageKey = kLanguageKey.toStdString();
	options.InitOption(languageKey, String());
	options.InitOption(OPT_SELECTED_LANGUAGE, 0);
	if (options.ImportOptions(path.toStdString()) != COption::OPT_OK)
		return;

	const auto imported = [&options](const String &name) {
		return std::find(options.saved().begin(), options.saved().end(), name)
			!= options.saved().end();
	};
	for (const OwnOption &option : own)
	{
		if (!imported(option.name))
			continue;
		const QVariant value = optionValue(options, option.name);
		// a number out of its range is left out (upstream's start puts the
		// default in its place)
		if (option.maximum > option.minimum
			&& (value.toInt() < option.minimum || value.toInt() > option.maximum))
			continue;
		option.save(value);
	}
	if (imported(languageKey))
	{
		const QString name = QString::fromStdString(options.GetString(languageKey));
		if (name.isEmpty() || languageByName(name) != nullptr)
			QSettings().setValue(kLanguageKey, name);
	}
	else if (imported(OPT_SELECTED_LANGUAGE))
	{
		// a language LibreMerge has no translation to leaves its own
		if (const Language *language = languageById(options.GetInt(OPT_SELECTED_LANGUAGE)))
			QSettings().setValue(kLanguageKey, QLatin1String(language->name));
	}
}

} // namespace

bool exportOptions(const QString &path)
{
	COptionsMgr *mgr = GetOptionsMgr();
	if (mgr == nullptr)
		return false;
	// the file is written again for each option: elsewhere, and where it
	// goes once, whole
	QTemporaryDir dir;
	if (!dir.isValid())
		return false;
	const QString working = dir.filePath(QStringLiteral("options.ini"));
	if (QFile::exists(path) && !QFile::copy(path, working))
		return false;
	// a copy of a read-only file is one
	if (QFile::exists(working))
		QFile::setPermissions(working, QFileDevice::ReadOwner | QFileDevice::WriteOwner);

	const String file = working.toStdString();
	if (mgr->ExportOptions(file, true) != COption::OPT_OK)
		return false;
	MemoryOptions options;
	for (const OwnOption &option : ownOptions())
		initOption(&options, option.name, option.value);
	const QString language = QSettings().value(kLanguageKey).toString();
	options.InitOption(kLanguageKey.toStdString(), language.toStdString());
	if (const Language *known = languageByName(language))
		options.InitOption(OPT_SELECTED_LANGUAGE, known->langId);
	if (options.ExportOptions(file, true) != COption::OPT_OK)
		return false;

	QFile written(working);
	if (!written.open(QIODevice::ReadOnly))
		return false;
	QSaveFile out(path);
	// a folder that takes no other file than this one
	out.setDirectWriteFallback(true);
	return out.open(QIODevice::WriteOnly) && out.write(written.readAll()) == written.size()
		&& out.commit();
}

bool importOptions(const QString &path)
{
	COptionsMgr *mgr = GetOptionsMgr();
	if (mgr == nullptr)
		return false;
	const String filterBefore = mgr->GetString(OPT_FILEFILTER_CURRENT);
	// the colors a file gives as the system's are the system's own, as in
	// a scheme's
	if (!importColorScheme(path))
		return false;
	// ImportOptions takes only the options there are. The line and the
	// substitution filters have some each, which reading the filters adds
	// up to the number just imported: the ones the file has more of come
	// with a second import. (Upstream imports once: those filters come out
	// empty.)
	reloadFilters();
	mgr->ImportOptions(path.toStdString());
	reloadFilters();
	importOwnOptions(path);
	mgr->FlushOptions();

	// the file types' extensions, handed to the type lookup, and the file
	// filter
	String extensions[LangServices::SRC_MAX_ENTRY];
	Options::EditorSyntax::Load(mgr, extensions);
	Options::EditorSyntax::Save(mgr, extensions);
	const String filter = mgr->GetString(OPT_FILEFILTER_CURRENT);
	if (filter != filterBefore)
		useFileFilterMask(QString::fromStdString(filter));
	// the colors on the windows, and the scheme of the mode in effect when
	// the file's colors are the other mode's
	reloadColors();
	Theme::instance()->colorsChanged();
	return true;
}

} // namespace lm
