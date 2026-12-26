// SPDX-License-Identifier: GPL-3.0-or-later
#include "pch.h"
#include "Translations.h"
#include "NewComparisonView.h"
#include "ArchiveCompare.h"
#include "FileFilterCombo.h"
#include "FileFilterMenu.h"
#include "EngineOptions.h"
#include "FileFilters.h"
#include "OptionsDialog.h"
#include "StarPrompt.h"
#include "MessageBoxes.h"
#include "ProjectFile.h"
#include "OptionsDef.h"
#include "OptionsMgr.h"
#include "OptionsProject.h"

#include <QAbstractItemView>
#include <QActionGroup>
#include <QCheckBox>
#include <QComboBox>
#include <QCompleter>
#include <QDir>
#include <QDragEnterEvent>
#include <QFileSystemModel>
#include <QFileDialog>
#include <QFileInfo>
#include <QFrame>
#include <QGridLayout>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QShortcut>
#include <QMimeData>
#include <QPushButton>
#include <QSettings>
#include <QToolButton>
#include <QTimer>
#include <QUrl>
#include <QVBoxLayout>

namespace
{

const QString kHistoryKey = QStringLiteral("NewComparison/History");
constexpr int kHistoryMax = 12;

/** WinMerge's OPT_AUTO_COMPLETE_SOURCE on a path field: suggestions from
    the file system as the path is typed, from the recent paths, or none. */
void applyAutoComplete(QComboBox *combo)
{
	QCompleter *completer = nullptr;
	switch (OptionsDialog::autoCompleteSource())
	{
	case OptionsDialog::AutoCompleteDisabled:
		break;
	case OptionsDialog::AutoCompleteFileSystem:
	{
		completer = new QCompleter(combo);
		auto *model = new QFileSystemModel(completer);
		model->setOption(QFileSystemModel::DontWatchForChanges);
		model->setFilter(QDir::AllDirs | QDir::Files | QDir::Drives
			| QDir::NoDotAndDotDot);
		model->setRootPath(QString());
		completer->setModel(model);
#if defined(Q_OS_MACOS) || defined(Q_OS_WIN)
		completer->setCaseSensitivity(Qt::CaseInsensitive);
#else
		completer->setCaseSensitivity(Qt::CaseSensitive);
#endif
		break;
	}
	case OptionsDialog::AutoCompleteRecentList:
		completer = new QCompleter(combo->model(), combo);
		completer->setCaseSensitivity(Qt::CaseInsensitive);
		break;
	}
	if (completer != nullptr)
		completer->setCompletionMode(QCompleter::PopupCompletion);
	// null drops the combo's own inline completion too: "Disabled"
	combo->setCompleter(completer);
}

} // namespace

NewComparisonView::NewComparisonView(QWidget *parent)
	: QWidget(parent)
{
	setAcceptDrops(true);

	auto *outer = new QVBoxLayout(this);
	outer->setContentsMargins(0, 0, 0, 0);
	outer->setSpacing(0);

	auto *content = new QWidget(this);
	auto *layout = new QVBoxLayout(content);
	layout->setContentsMargins(40, 24, 40, 16);
	layout->setSpacing(6);

	// wordmark + top-right buttons (WinMerge-style header)
	auto *header = new QGridLayout;
	auto *wordmark = new QLabel(QStringLiteral(
		"<span style=\"font-size:34px;font-weight:800;color:#2b6c80\">Libre</span>"
		"<span style=\"font-size:34px;font-weight:800;color:#d97c00\">Merge</span>"), content);
	header->addWidget(wordmark, 0, 0, 2, 1, Qt::AlignLeft | Qt::AlignTop);
	header->setColumnStretch(1, 1);
	// a split button, as upstream's IDC_OPTIONS: the button opens the
	// Options, its arrow the compare options this screen compares with
	auto *optionsButton = new QToolButton(content);
	optionsButton->setObjectName(QStringLiteral("selectorOptions"));
	optionsButton->setToolButtonStyle(Qt::ToolButtonTextOnly);
	optionsButton->setPopupMode(QToolButton::MenuButtonPopup);
	connect(optionsButton, &QToolButton::clicked, this, [this]() {
		QMetaObject::invokeMethod(window(), "showOptions");
	});
	header->addWidget(optionsButton, 0, 2);
	layout->addLayout(header);
	layout->addSpacing(10);

	const QStringList pathHistory = savedHistory();
	for (int i = 0; i < 3; ++i)
	{
		auto *title = new QLabel(content);
		QFont bold = title->font();
		bold.setBold(true);
		title->setFont(bold);
		layout->addWidget(title);

		m_slots[i].path = new QComboBox(content);
		m_slots[i].path->setEditable(true);
		m_slots[i].path->setInsertPolicy(QComboBox::NoInsert);
		m_slots[i].path->addItems(pathHistory);
		applyAutoComplete(m_slots[i].path);
		m_slots[i].path->view()->installEventFilter(this);
		m_slots[i].path->setCurrentText(QString());
		// the editable combo's line edit must not swallow drops: it would
		// paste the raw "file://" URI (evpix's report on Linux, #2); with
		// drops off the event reaches our dropEvent, which resolves the
		// local path and targets the slot under the cursor
		m_slots[i].path->lineEdit()->setAcceptDrops(false);
		// Enter in a path field starts the comparison, like WinMerge's
		// open screen (Enter fires IDOK/OnOK there). The button's
		// default flag alone only works inside a QDialog, and this page
		// lives in a tab. With the dropdown open, Enter still just
		// picks the highlighted item.
		connect(m_slots[i].path->lineEdit(), &QLineEdit::returnPressed,
			this, &NewComparisonView::compare);
		layout->addWidget(m_slots[i].path);

		auto *row = new QGridLayout;
		m_slots[i].readOnly = new QCheckBox(content);
		row->addWidget(m_slots[i].readOnly, 0, 0);
		auto *swapButton = new QPushButton(content);
		const int a = (i == 2) ? 0 : i;
		const int b = (i == 0) ? 1 : 2;
		connect(swapButton, &QPushButton::clicked, this, [this, a, b]() { swapSlots(a, b); });
		row->addWidget(swapButton, 0, 1);
		row->setColumnStretch(2, 1);
		auto *browseButton = new QToolButton(content);
		browseButton->setPopupMode(QToolButton::InstantPopup);
		auto *browseMenu = new QMenu(browseButton);
		QAction *file = browseMenu->addAction(QString(), this, [this, i]() { browse(i, false); });
		QAction *folder = browseMenu->addAction(QString(), this, [this, i]() { browse(i, true); });
		lm::translateUi(title, [this, title, i, a, b, swapButton, browseButton, file, folder]() {
			const QString slotTitles[3] = {
				tr("1st File or Folder"),
				tr("2nd File or Folder"),
				tr("3rd File or Folder (Optional)"),
			};
			title->setText(slotTitles[i]);
			m_slots[i].path->setToolTip(tr("Shift+Delete on the open list "
				"removes the highlighted recent path"));
			// what the field itself takes: the list and the Browse button
			// speak for themselves (the German review, issue #8)
			m_slots[i].path->lineEdit()->setPlaceholderText(
				tr("Type a path or drop a file or folder here"));
			m_slots[i].readOnly->setText(tr("Read-only"));
			swapButton->setText(tr("\xE2\x87\x85 Swap %1 | %2").arg(a + 1).arg(b + 1));
			browseButton->setText(tr("Browse..."));
			file->setText(tr("File..."));
			folder->setText(tr("Folder..."));
		});
		browseButton->setMenu(browseMenu);
		row->addWidget(browseButton, 0, 3);
		layout->addLayout(row);
		layout->addSpacing(8);
	}

	// WinMerge's "Folder: Filter" group: the file filter a folder
	// comparison goes by, typed here, put together from the button's
	// menu or picked in Tools > Filters, and whether it takes the
	// subfolders in
	m_filterTitle = new QLabel(content);
	QFont filterBold = m_filterTitle->font();
	filterBold.setBold(true);
	m_filterTitle->setFont(filterBold);
	layout->addWidget(m_filterTitle);
	auto *filterRow = new QHBoxLayout;
	m_filterCombo = new FileFilterCombo(content);
	m_filterCombo->setObjectName(QStringLiteral("folderFilter"));
	m_filterCombo->loadHistory();
	// parsed with the preset filters at hand, like the filter in use
	m_filterCombo->setChecker([](const QString &text) {
		return lm::fileFilterErrors(lm::cloneFileFilter().get(), text);
	});
	// the filter in use, put on top of the list when it is not there
	m_filterCombo->setMask(lm::fileFilterMask(), true);
	filterRow->addWidget(m_filterCombo, 1);
	// a split button, as upstream's: the button opens Tools > Filters, its
	// arrow the menu of ready-made changes to the field's mask
	m_selectFilterButton = new QToolButton(content);
	m_selectFilterButton->setObjectName(QStringLiteral("selectFilter"));
	m_selectFilterButton->setToolButtonStyle(Qt::ToolButtonTextOnly);
	m_selectFilterButton->setPopupMode(QToolButton::MenuButtonPopup);
	connect(m_selectFilterButton, &QToolButton::clicked, this, [this]() {
		const QString before = m_filterCombo->mask().trimmed();
		QMetaObject::invokeMethod(window(), "showFilters");
		// what the dialog left in use takes the field over
		const QString now = lm::fileFilterMask();
		if (before != now)
			m_filterCombo->setMask(now, false);
	});
	filterRow->addWidget(m_selectFilterButton);
	layout->addLayout(filterRow);
	// OPT_CMP_INCLUDE_SUBDIRS, saved as Compare runs (COpenView::OnOK)
	m_includeSubfolders = new QCheckBox(content);
	m_includeSubfolders->setObjectName(QStringLiteral("includeSubfolders"));
	m_includeSubfolders->setChecked(lm::includeSubfolders());
	layout->addWidget(m_includeSubfolders);

	layout->addStretch(1);
	// (where the request for a star goes, see below)
	const int starPlace = layout->count();

	auto *buttons = new QGridLayout;
	buttons->setColumnStretch(0, 1);
	// upstream's Save Project split button: the button saves the screen as
	// a project file, its arrow opens one (File > Open Project) or loads
	// one into the screen (IDR_POPUP_PROJECT)
	auto *saveProjectButton = new QToolButton(content);
	saveProjectButton->setObjectName(QStringLiteral("saveProject"));
	saveProjectButton->setToolButtonStyle(Qt::ToolButtonTextOnly);
	saveProjectButton->setPopupMode(QToolButton::MenuButtonPopup);
	connect(saveProjectButton, &QToolButton::clicked, this, &NewComparisonView::saveProject);
	auto *projectMenu = new QMenu(saveProjectButton);
	projectMenu->setObjectName(QStringLiteral("projectMenu"));
	// the shortcut is File > Open Project's, shown here as upstream's
	// "\tCtrl+J"
	QAction *openProject = projectMenu->addAction(QString());
	openProject->setObjectName(QStringLiteral("openProject"));
	connect(openProject, &QAction::triggered, this, [this]() {
		QMetaObject::invokeMethod(window(), "openProject");
	});
	QAction *loadProject = projectMenu->addAction(QString());
	loadProject->setObjectName(QStringLiteral("loadProject"));
	connect(loadProject, &QAction::triggered, this, &NewComparisonView::loadProject);
	QAction *saveProject = projectMenu->addAction(QString());
	saveProject->setObjectName(QStringLiteral("saveProjectItem"));
	connect(saveProject, &QAction::triggered, this, &NewComparisonView::saveProject);
	saveProjectButton->setMenu(projectMenu);
	buttons->addWidget(saveProjectButton, 0, 0, Qt::AlignLeft);
	auto *compareButton = new QPushButton(content);
	compareButton->setDefault(true);
	m_compareButton = compareButton;
	connect(compareButton, &QPushButton::clicked, this, &NewComparisonView::compare);
	// Enter anywhere on the page starts the comparison, the IDOK
	// semantics of WinMerge's open dialog. The returnPressed hookup on
	// the path fields alone was not enough: with the focus elsewhere
	// (or older Qt routing the key into the history completer) the
	// press never reached them. No button here has autoDefault (the
	// page is not a QDialog), so the key is free; an open dropdown or
	// completer popup still grabs it first to pick the highlighted item.
	for (const Qt::Key key : { Qt::Key_Return, Qt::Key_Enter })
	{
		auto *shortcut = new QShortcut(QKeySequence(key), this);
		// window scope, not widget scope: after a drag and drop the
		// focus may sit outside this page (the tab bar), where a
		// child-scoped shortcut never fires. The visibility guard
		// keeps Enter working normally on the other tabs.
		shortcut->setContext(Qt::WindowShortcut);
		connect(shortcut, &QShortcut::activated, this, [this]() {
			if (isVisible())
				compare();
		});
	}
	// upstream's Compare is a split button: its arrow opens the files in
	// a window of choice. Compare keeps its look of the default button,
	// the arrow sits right next to it
	auto *compareRow = new QHBoxLayout;
	compareRow->setSpacing(0);
	compareRow->addWidget(compareButton);
	m_compareAsButton = new QToolButton(content);
	m_compareAsButton->setObjectName(QStringLiteral("compareAs"));
	m_compareAsButton->setArrowType(Qt::DownArrow);
	// the menu drops from the arrow (a menu set on the button would add
	// Qt's own indicator to the arrow)
	connect(m_compareAsButton, &QToolButton::clicked, this,
		&NewComparisonView::popUpCompareAsMenu);
	compareRow->addWidget(m_compareAsButton);
	buttons->addLayout(compareRow, 0, 1);
	auto *cancelButton = new QPushButton(content);
	connect(cancelButton, &QPushButton::clicked, this, &NewComparisonView::cancelled);
	buttons->addWidget(cancelButton, 0, 2);
	layout->addLayout(buttons);

	// LibreMerge's one request of its users, in the room the screen has
	// to spare above the buttons, and only when it is due (see
	// StarPrompt). It is made after them: the Tab key reaches Compare
	// and Cancel as it always did, and the strip last.
	if (QWidget *starBar = lm::StarPrompt::instance()->createBar(content))
		layout->insertWidget(starPlace, starBar);

	outer->addWidget(content, 1);

	auto *line = new QFrame(this);
	line->setFrameShape(QFrame::HLine);
	line->setFrameShadow(QFrame::Sunken);
	outer->addWidget(line);
	m_hint = new QLabel(this);
	m_hint->setContentsMargins(8, 4, 8, 4);
	outer->addWidget(m_hint);

	// the paths are checked as they change: typed, picked, swapped,
	// dropped or browsed all go through the edit text
	m_verifyTimer = new QTimer(this);
	m_verifyTimer->setSingleShot(true);
	m_verifyTimer->setInterval(150);
	connect(m_verifyTimer, &QTimer::timeout, this, &NewComparisonView::verifyPaths);
	for (Slot &slot : m_slots)
		connect(slot.path, &QComboBox::editTextChanged,
			m_verifyTimer, qOverload<>(&QTimer::start));
	lm::translateUi(this, [this, optionsButton, saveProjectButton, openProject, loadProject,
		saveProject, compareButton, cancelButton]() {
		optionsButton->setText(tr("Options..."));
		m_filterTitle->setText(tr("Folder: Filter"));
		// and WinMerge's example while the field is empty (the cue banner of
		// COpenView::OnInitialUpdate)
		m_filterCombo->lineEdit()->setPlaceholderText(
			tr("e.g. %1").arg(QStringLiteral("*.txt|fe:Size > 100KB")));
		m_selectFilterButton->setText(tr("Select..."));
		m_includeSubfolders->setText(tr("&Include subfolders"));
		saveProjectButton->setText(tr("Sa&ve Project..."));
		openProject->setText(tr("Open Pro&ject...") + QLatin1Char('\t')
			+ QKeySequence(Qt::CTRL | Qt::Key_J).toString(QKeySequence::NativeText));
		loadProject->setText(tr("&Load Project..."));
		saveProject->setText(tr("Sa&ve Project..."));
		compareButton->setText(tr("Compare"));
		cancelButton->setText(tr("Cancel"));
		m_compareAsButton->setToolTip(tr("Compare As"));
		m_compareAsButton->setFixedHeight(compareButton->sizeHint().height());

		// Rebuild just the menus. The paths, checks and pending compare
		// options belong to this page and stay as the user left them.
		delete m_diffOptionsMenu;
		delete m_compareAsMenu;
		delete m_filterMenu;
		m_diffOptionsMenu = new QMenu(optionsButton);
		buildDiffOptionsMenu();
		optionsButton->setMenu(m_diffOptionsMenu);
		m_compareAsMenu = new QMenu(m_compareAsButton);
		buildCompareAsMenu();
		m_filterMenu = new FileFilterMenu(this);
		m_filterMenu->setMaskSource([this]() { return m_filterCombo->mask(); });
		m_selectFilterButton->setMenu(m_filterMenu);
		connect(m_filterMenu, &FileFilterMenu::maskChosen, this,
			[this](const QString &mask) { m_filterCombo->setMask(mask, false); });
		connect(m_filterMenu, &FileFilterMenu::reopenRequested, m_selectFilterButton,
			&QToolButton::showMenu, Qt::QueuedConnection);
		verifyPaths();
	});
	// the compare options as saved (COpenView::OnInitialUpdate)
	refreshOptions();
}

void NewComparisonView::refreshOptions()
{
	COptionsMgr *mgr = GetOptionsMgr();
	if (mgr == nullptr)
		return;
	m_ignoreWhite = mgr->GetInt(OPT_CMP_IGNORE_WHITESPACE);
	m_ignoreBlankLines = mgr->GetBool(OPT_CMP_IGNORE_BLANKLINES);
	m_ignoreCase = mgr->GetBool(OPT_CMP_IGNORE_CASE);
	m_ignoreEol = mgr->GetBool(OPT_CMP_IGNORE_EOL);
	m_ignoreNumbers = mgr->GetBool(OPT_CMP_IGNORE_NUMBERS);
	m_ignoreCodepage = mgr->GetBool(OPT_CMP_IGNORE_CODEPAGE);
	m_filterCommentsLines = mgr->GetBool(OPT_CMP_FILTER_COMMENTLINES);
	m_ignoreMissingTrailingEol = mgr->GetBool(OPT_CMP_IGNORE_MISSING_TRAILING_EOL);
	m_ignoreLineBreaks = mgr->GetBool(OPT_CMP_IGNORE_LINE_BREAKS);
	m_compareMethod = mgr->GetInt(OPT_CMP_METHOD);
}

void NewComparisonView::saveCompareOptions() const
{
	COptionsMgr *mgr = GetOptionsMgr();
	if (mgr == nullptr)
		return;
	mgr->SaveOption(OPT_CMP_IGNORE_WHITESPACE, m_ignoreWhite);
	mgr->SaveOption(OPT_CMP_IGNORE_BLANKLINES, m_ignoreBlankLines);
	mgr->SaveOption(OPT_CMP_IGNORE_CASE, m_ignoreCase);
	mgr->SaveOption(OPT_CMP_IGNORE_EOL, m_ignoreEol);
	mgr->SaveOption(OPT_CMP_IGNORE_NUMBERS, m_ignoreNumbers);
	mgr->SaveOption(OPT_CMP_IGNORE_CODEPAGE, m_ignoreCodepage);
	mgr->SaveOption(OPT_CMP_FILTER_COMMENTLINES, m_filterCommentsLines);
	// upstream leaves these two out here, so what its menu says of them
	// never reached the comparison: corrected
	mgr->SaveOption(OPT_CMP_IGNORE_MISSING_TRAILING_EOL, m_ignoreMissingTrailingEol);
	mgr->SaveOption(OPT_CMP_IGNORE_LINE_BREAKS, m_ignoreLineBreaks);
	mgr->SaveOption(OPT_CMP_METHOD, m_compareMethod);
}

void NewComparisonView::buildDiffOptionsMenu()
{
	QMenu *menu = m_diffOptionsMenu;
	menu->setObjectName(QStringLiteral("diffOptionsMenu"));
	// W&hitespaces, three choices (OnDiffWhitespace)
	QMenu *whitespaces = menu->addMenu(tr("W&hitespaces"));
	auto *whiteGroup = new QActionGroup(whitespaces);
	const char *const whiteTexts[] = {
		QT_TR_NOOP("Com&pare"), QT_TR_NOOP("I&gnore Changes"), QT_TR_NOOP("Ig&nore All"),
	};
	QList<QAction *> whiteActions;
	for (int value = 0; value < 3; ++value)
	{
		QAction *action = whitespaces->addAction(tr(whiteTexts[value]));
		action->setObjectName(QStringLiteral("diffWhitespace%1").arg(value));
		action->setCheckable(true);
		whiteGroup->addAction(action);
		connect(action, &QAction::triggered, this, [this, value]() { m_ignoreWhite = value; });
		whiteActions.append(action);
	}
	// the toggles, each of a member of the screen's own
	struct Toggle { const char *text; const char *name; bool NewComparisonView::*member; };
	const Toggle toggles[] = {
		{ QT_TR_NOOP("Ignore Blan&k Lines"), "diffIgnoreBlankLines", &NewComparisonView::m_ignoreBlankLines },
		{ QT_TR_NOOP("Ignore &Case"), "diffIgnoreCase", &NewComparisonView::m_ignoreCase },
		{ QT_TR_NOOP("Igno&re EOL Differences (Windows/Unix/Mac)"), "diffIgnoreEol", &NewComparisonView::m_ignoreEol },
		{ QT_TR_NOOP("Ignore Codepage &Differences"), "diffIgnoreCodepage", &NewComparisonView::m_ignoreCodepage },
		{ QT_TR_NOOP("Ignore Num&bers"), "diffIgnoreNumbers", &NewComparisonView::m_ignoreNumbers },
		{ QT_TR_NOOP("Ignore C&omment Differences"), "diffIgnoreComments", &NewComparisonView::m_filterCommentsLines },
		{ QT_TR_NOOP("Ignore &Missing Trailing EOL"), "diffIgnoreMissingTrailingEol", &NewComparisonView::m_ignoreMissingTrailingEol },
		{ QT_TR_NOOP("Ignore Line &Breaks (Treat as Spaces)"), "diffIgnoreLineBreaks", &NewComparisonView::m_ignoreLineBreaks },
	};
	QList<QPair<QAction *, bool NewComparisonView::*>> toggleActions;
	for (const Toggle &toggle : toggles)
	{
		QAction *action = menu->addAction(tr(toggle.text));
		action->setObjectName(QLatin1String(toggle.name));
		action->setCheckable(true);
		bool NewComparisonView::*member = toggle.member;
		connect(action, &QAction::triggered, this, [this, member](bool on) { this->*member = on; });
		toggleActions.append({ action, member });
	}
	menu->addSeparator();
	// &Compare Method, the seven of OnCompareMethod
	QMenu *methods = menu->addMenu(tr("&Compare Method"));
	auto *methodGroup = new QActionGroup(methods);
	QList<QAction *> methodActions;
	for (int method = 0; method < lm::kCompareMethodCount; ++method)
	{
		QAction *action = methods->addAction(lm::compareMethodName(method));
		action->setObjectName(QStringLiteral("diffCompareMethod%1").arg(method));
		action->setCheckable(true);
		methodGroup->addAction(action);
		connect(action, &QAction::triggered, this, [this, method]() { m_compareMethod = method; });
		methodActions.append(action);
	}
	// the checks show the screen's options as the menu opens
	// (OnUpdateDiff*, OnUpdateCompareMethod)
	connect(menu, &QMenu::aboutToShow, this,
		[this, whiteActions, toggleActions, methodActions]() {
			for (int value = 0; value < whiteActions.size(); ++value)
				whiteActions.at(value)->setChecked(value == m_ignoreWhite);
			for (const auto &toggle : toggleActions)
				toggle.first->setChecked(this->*toggle.second);
			for (int method = 0; method < methodActions.size(); ++method)
				methodActions.at(method)->setChecked(method == m_compareMethod);
		});
}

QList<NewComparisonView::CompareAsChoice> NewComparisonView::compareAsChoices()
{
	using WindowType = lm::CommandLine::WindowType;
	return {
		{ tr("&Text"), QStringLiteral("compareAsText"), WindowType::Text },
		{ tr("T&able"), QStringLiteral("compareAsTable"), WindowType::Table },
		{ tr("&Binary"), QStringLiteral("compareAsBinary"), WindowType::Binary },
		{ tr("&Image"), QStringLiteral("compareAsImage"), WindowType::Image },
		{ tr("A&rchive"), QStringLiteral("compareAsArchive"), WindowType::Folder },
	};
}

void NewComparisonView::popUpCompareAsMenu()
{
	m_compareAsMenu->exec(m_compareAsButton->mapToGlobal(
		QPoint(0, m_compareAsButton->height())));
}

void NewComparisonView::buildCompareAsMenu()
{
	using WindowType = lm::CommandLine::WindowType;
	m_compareAsMenu->setObjectName(QStringLiteral("compareAsMenu"));
	QList<QAction *> actions;
	for (const CompareAsChoice &window : compareAsChoices())
	{
		QAction *action = m_compareAsMenu->addAction(window.text);
		action->setObjectName(window.name);
		const WindowType type = window.type;
		connect(action, &QAction::triggered, this, [this, type]() { compareAs(type); });
		actions.append(action);
	}
	connect(m_compareAsMenu, &QMenu::aboutToShow, this, [this, actions]() {
		const bool files = filesToCompareAs();
		for (QAction *action : actions)
			action->setEnabled(files);
	});
}

bool NewComparisonView::filesToCompareAs() const
{
	// every path given is a file (archives included), as the paths' check
	// enables the unpacker field upstream (bIsaFileCompare)
	bool any = false;
	for (const Slot &slot : m_slots)
	{
		const QString path = slot.path->currentText().trimmed();
		if (path.isEmpty())
			continue;
		if (!QFileInfo(path).isFile())
			return false;
		any = true;
	}
	return any;
}

void NewComparisonView::setCompareEnabled(bool enabled)
{
	m_compareButton->setEnabled(enabled);
	m_compareAsButton->setEnabled(enabled);
}

/** WinMerge's check of the open dialog's paths (UpdateButtonStatesThread):
    the status names the invalid paths or a file and folder mix, and
    Compare is enabled once any path exists. Archives count as folders.
    One liberty: with every field empty the status stays the neutral
    prompt rather than "Both paths are invalid!". */
void NewComparisonView::verifyPaths()
{
	m_verifyTimer->stop();
	const QString prompt = tr("Select two (or three) folders/files to compare.");
	if (!OptionsDialog::verifyOpenPaths())
	{
		setCompareEnabled(true);
		showFilterGroup(true, true);
		return;
	}
	// a project file to open: Compare opens it, nothing else is asked of
	// the paths (bProject)
	if (projectInFirstField())
	{
		setCompareEnabled(true);
		showFilterGroup(true, false);
		setHint(prompt, false);
		return;
	}

	enum Kind { Missing, File, Folder };
	QString paths[3];
	Kind kind[3] = { Missing, Missing, Missing };
	bool folderLike[3] = {};
	bool anyExists = false;
	for (int i = 0; i < 3; ++i)
	{
		paths[i] = m_slots[i].path->currentText().trimmed();
		const QFileInfo info(paths[i]);
		if (!paths[i].isEmpty() && info.exists())
			kind[i] = info.isDir() ? Folder : File;
		folderLike[i] = kind[i] == Folder
			|| (kind[i] == File && lm::isArchiveFile(paths[i]));
		anyExists = anyExists || kind[i] != Missing;
	}
	setCompareEnabled(anyExists);
	// the filter group (OnUpdateStatus): shown for a folder comparison,
	// or while no path says it is a file comparison; usable once a folder
	// or an archive is among the paths
	bool fileCompare = false, folderCompare = false;
	for (int i = 0; i < 3; ++i)
	{
		fileCompare = fileCompare || kind[i] == File;
		folderCompare = folderCompare || folderLike[i];
	}
	showFilterGroup(folderCompare || !fileCompare, folderCompare);
	if (paths[0].isEmpty() && paths[1].isEmpty() && paths[2].isEmpty())
	{
		setHint(prompt, false);
		return;
	}

	const bool bad[3] = { kind[0] == Missing, kind[1] == Missing, kind[2] == Missing };
	QString message;
	if (paths[2].isEmpty())
	{
		if (bad[0] && bad[1])
			message = tr("Both paths are invalid!");
		else if (bad[0])
			message = tr("Left (1st) path is invalid!");
		else if (bad[1])
		{
			// a lone file with nothing on the right is still a start
			if (!(kind[0] == File && paths[1].isEmpty()))
				message = tr("Right (2nd) path is invalid!");
		}
		else if (kind[0] != kind[1] && !(folderLike[0] && folderLike[1]))
			message = tr("Cannot compare file and folder!");
	}
	else if (bad[0] && bad[1] && bad[2])
		message = tr("All paths are invalid!");
	else if (bad[1] && bad[2])
		message = tr("Middle (2nd) and Right (3rd) paths are invalid!");
	else if (bad[0] && bad[2])
		message = tr("Left (1st) and Right (3rd) paths are invalid!");
	else if (bad[2])
		message = tr("Right (3rd) path is invalid!");
	else if (bad[0] && bad[1])
		message = tr("Left (1st) and Middle (2nd) paths are invalid!");
	else if (bad[1])
		message = tr("Middle (2nd) path is invalid!");
	else if (bad[0])
		message = tr("Left (1st) path is invalid!");
	else if ((kind[0] != kind[1] || kind[0] != kind[2])
		&& !(folderLike[0] && folderLike[1] && folderLike[2]))
		message = tr("Cannot compare file and folder!");
	setHint(message.isEmpty() ? prompt : message, !message.isEmpty());
}

void NewComparisonView::showFilterGroup(bool visible, bool enabled)
{
	// "Include subfolders" with them (COpenView::UpdateButtonStates)
	for (QWidget *widget : { static_cast<QWidget *>(m_filterTitle),
			static_cast<QWidget *>(m_filterCombo),
			static_cast<QWidget *>(m_selectFilterButton),
			static_cast<QWidget *>(m_includeSubfolders) })
	{
		if (widget == nullptr)
			continue;
		widget->setVisible(visible);
		widget->setEnabled(enabled);
	}
}

/** COpenView::OnOK: the field's filter is the file filter from now on,
    "*.*" when the field is empty, and joins the field's history. */
void NewComparisonView::applyFileFilter()
{
	QString filter = m_filterCombo->mask().trimmed();
	const QString prefix = tr("[F] ");
	if (filter.startsWith(prefix))
		filter.remove(0, prefix.length());
	if (filter.isEmpty())
		filter = QStringLiteral("*.*");
	lm::setFileFilterMask(filter);
	m_filterCombo->setMask(filter, false);
	m_filterCombo->saveHistory();
}

QString NewComparisonView::hintForTest() const
{
	return m_hint->text();
}

bool NewComparisonView::compareEnabledForTest() const
{
	return m_compareButton->isEnabled();
}

void NewComparisonView::focusFirstField()
{
	m_slots[0].path->setFocus();
}

void NewComparisonView::addPaths(const QStringList &paths)
{
	int slot = 0;
	for (const QString &path : paths)
	{
		while (slot < 3 && !m_slots[slot].path->currentText().trimmed().isEmpty())
			++slot;
		if (slot >= 3)
			break;
		m_slots[slot].path->setCurrentText(QFileInfo(path).absoluteFilePath());
	}
}

void NewComparisonView::dragEnterEvent(QDragEnterEvent *event)
{
	if (event->mimeData()->hasUrls())
		event->acceptProposedAction();
}

void NewComparisonView::dropEvent(QDropEvent *event)
{
	QStringList paths;
	for (const QUrl &url : event->mimeData()->urls())
	{
		if (url.isLocalFile())
			paths.append(url.toLocalFile());
	}
	if (paths.isEmpty())
		return;

	// dropping directly onto a slot's row targets that slot
	for (int i = 0; i < 3; ++i)
	{
		const QRect area = m_slots[i].path->geometry()
			.adjusted(0, -24, 0, 28)
			.translated(m_slots[i].path->parentWidget()->mapTo(this, QPoint(0, 0)));
		if (area.contains(event->position().toPoint()))
		{
			m_slots[i].path->setCurrentText(QFileInfo(paths.first()).absoluteFilePath());
			paths.removeFirst();
			break;
		}
	}
	addPaths(paths);
	event->acceptProposedAction();
}

void NewComparisonView::swapSlots(int a, int b)
{
	const QString pathA = m_slots[a].path->currentText();
	const bool roA = m_slots[a].readOnly->isChecked();
	m_slots[a].path->setCurrentText(m_slots[b].path->currentText());
	m_slots[a].readOnly->setChecked(m_slots[b].readOnly->isChecked());
	m_slots[b].path->setCurrentText(pathA);
	m_slots[b].readOnly->setChecked(roA);
}

void NewComparisonView::browse(int slot, bool folder)
{
	const QString start = QFileInfo(m_slots[slot].path->currentText()).absolutePath();
	const QString path = folder
		? QFileDialog::getExistingDirectory(this, tr("Select Folder"), start)
		: QFileDialog::getOpenFileName(this, tr("Select File"), start);
	if (!path.isEmpty())
		m_slots[slot].path->setCurrentText(path);
}

void NewComparisonView::setHint(const QString &text, bool error)
{
	m_hint->setText(text);
	m_hint->setStyleSheet(error ? QStringLiteral("color:#c03030") : QString());
}

QStringList NewComparisonView::savedHistory()
{
	return QSettings().value(kHistoryKey).toStringList();
}

void NewComparisonView::clearSavedHistory()
{
	QSettings().remove(kHistoryKey);
}

bool NewComparisonView::eventFilter(QObject *watched, QEvent *event)
{
	if (event->type() == QEvent::KeyPress)
	{
		const auto *key = static_cast<QKeyEvent *>(event);
		// Mac keyboards label Backspace "delete"; forward delete is fn+delete
		if ((key->key() == Qt::Key_Delete || key->key() == Qt::Key_Backspace)
			&& key->modifiers() == Qt::ShiftModifier)
		{
			for (Slot &slot : m_slots)
			{
				if (watched != slot.path->view())
					continue;
				const QModelIndex current = slot.path->view()->currentIndex();
				if (current.isValid())
					forgetPath(slot.path->itemText(current.row()));
				return true;
			}
		}
	}
	return QWidget::eventFilter(watched, event);
}

void NewComparisonView::forgetPath(const QString &path)
{
	QStringList paths = savedHistory();
	paths.removeAll(path);
	QSettings().setValue(kHistoryKey, paths);
	for (Slot &slot : m_slots)
	{
		const int row = slot.path->findText(path, Qt::MatchExactly);
		if (row < 0)
			continue;
		// a path typed in the field stays even when it matches
		const QString typed = slot.path->currentText();
		slot.path->removeItem(row);
		slot.path->setCurrentText(typed);
	}
}

void NewComparisonView::reloadHistory()
{
	const QStringList paths = savedHistory();
	for (Slot &slot : m_slots)
	{
		// the typed paths stay; the recent-list completer shares the
		// combo's model, so it follows
		const QString typed = slot.path->currentText();
		slot.path->clear();
		slot.path->addItems(paths);
		slot.path->setCurrentText(typed);
	}
}

void NewComparisonView::rememberPaths(const QStringList &paths)
{
	QSettings settings;
	QStringList mru = settings.value(kHistoryKey).toStringList();
	for (const QString &path : paths)
	{
		mru.removeAll(path);
		mru.prepend(path);
	}
	while (mru.size() > kHistoryMax)
		mru.removeLast();
	settings.setValue(kHistoryKey, mru);
}

void NewComparisonView::compareAs(lm::CommandLine::WindowType windowType)
{
	const bool chosenWindow = windowType != lm::CommandLine::WindowType::Automatic;
	// one Enter can land here twice: QLineEdit emits returnPressed and then
	// ignores the key (for a dialog's default button), the key propagates
	// to the editable combo, which hands it back to the line edit for a
	// second returnPressed. The window-wide shortcut usually takes the key
	// first, but not when the window is inactive; either way one press is
	// one comparison, so repeats within the same event-loop cycle are
	// dropped.
	if (m_compareArmed)
		return;
	// Enter typed faster than the path check: decide on the paths as
	// they are now; a disabled Compare ignores Enter, like WinMerge's
	// default button
	if (m_verifyTimer->isActive())
		verifyPaths();
	if (!m_compareButton->isEnabled() || (chosenWindow && !filesToCompareAs()))
		return;
	m_compareArmed = true;
	QTimer::singleShot(0, this, [this]() { m_compareArmed = false; });
	// a project file as the first path, alone: it opens, in whatever
	// window was picked (LoadAndOpenProjectFile)
	if (projectInFirstField())
	{
		emit openProjectRequested(m_slots[0].path->currentText().trimmed());
		return;
	}

	QStringList paths;
	QList<bool> readOnly;
	for (int i = 0; i < 3; ++i)
	{
		QString path = m_slots[i].path->currentText().trimmed();
		if (path.isEmpty())
			continue;
		// pasted or typed "file://" URIs still resolve (percent-encoding
		// included) instead of failing as nonexistent paths
		if (path.startsWith(QStringLiteral("file://")))
		{
			const QString local = QUrl(path).toLocalFile();
			if (!local.isEmpty())
				path = local;
		}
		paths.append(path);
		readOnly.append(m_slots[i].readOnly->isChecked());
	}
	Request request;
	request.windowType = windowType;
	// the first path alone: WinMerge's self-compare for a file (a folder
	// alone does nothing there), in the window picked too, without
	// touching the path history
	if (paths.size() == 1 && !m_slots[0].path->currentText().trimmed().isEmpty())
	{
		const QFileInfo info(paths.first());
		if (info.isFile())
		{
			applyFileFilter();
			lm::saveIncludeSubfolders(m_includeSubfolders->isChecked());
			request.paths = paths;
			request.readOnly = readOnly;
			emit compareRequested(request);
		}
		else if (!info.exists())
			setHint(tr("Path does not exist: %1").arg(paths.first()), true);
		return;
	}
	if (paths.size() < 2)
	{
		setHint(tr("Select two (or three) folders/files to compare."), true);
		return;
	}

	// archives count as folders: they extract and compare as such, alone
	// or against real folders, like WinMerge; in a window picked from the
	// arrow, they are files like any other
	int plainFiles = 0, folderLike = 0;
	for (const QString &path : paths)
	{
		const QFileInfo info(path);
		if (info.isDir() || (!chosenWindow && info.isFile() && lm::isArchiveFile(path)))
			++folderLike;
		else if (info.isFile())
			++plainFiles;
		else
		{
			setHint(tr("Path does not exist: %1").arg(path), true);
			return;
		}
	}
	const bool folders = folderLike == paths.size();
	if (!folders && plainFiles != paths.size())
	{
		setHint(tr("Mixing files and folders is not supported: select two or "
			"three files, or two or three folders or archives."), true);
		return;
	}
	rememberPaths(paths);
	applyFileFilter();
	lm::saveIncludeSubfolders(m_includeSubfolders->isChecked());
	// the options of the Options button's arrow are the ones in use from
	// now on
	saveCompareOptions();
	request.paths = paths;
	request.readOnly = readOnly;
	request.folders = folders;
	request.hiddenItems = m_hiddenItems;
	emit compareRequested(request);
}

bool NewComparisonView::projectInFirstField() const
{
	const QString first = m_slots[0].path->currentText().trimmed();
	return !first.isEmpty() && m_slots[1].path->currentText().trimmed().isEmpty()
		&& lm::ProjectFile::isProjectFile(first);
}

namespace
{

std::function<QString(bool)> &projectFileNameForTest()
{
	static std::function<QString(bool)> answer;
	return answer;
}

} // namespace

void NewComparisonView::setProjectFileNameForTest(std::function<QString(bool open)> answer)
{
	projectFileNameForTest() = std::move(answer);
}

QString NewComparisonView::askProjectFileName(QWidget *parent, bool open)
{
	COptionsMgr *mgr = GetOptionsMgr();
	QString fileName;
	if (projectFileNameForTest())
		fileName = projectFileNameForTest()(open);
	else
	{
		const QString folder = mgr != nullptr
			? QString::fromStdString(mgr->GetString(OPT_PROJECTS_PATH)) : QString();
		const QString filter = tr("WinMerge Project Files (*.WinMerge)");
		if (open)
			fileName = QFileDialog::getOpenFileName(parent, QString(), folder, filter);
		else
		{
			// a name typed without the extension takes it
			QFileDialog dialog(parent, QString(), folder, filter);
			dialog.setAcceptMode(QFileDialog::AcceptSave);
			dialog.setDefaultSuffix(lm::ProjectFile::extension());
			if (dialog.exec() == QDialog::Accepted && !dialog.selectedFiles().isEmpty())
				fileName = dialog.selectedFiles().first();
		}
	}
	if (fileName.isEmpty())
		return QString();
	// its folder is where the next one is looked for
	if (mgr != nullptr)
		mgr->SaveOption(OPT_PROJECTS_PATH, QFileInfo(fileName).absolutePath().toStdString());
	return fileName;
}

void NewComparisonView::loadProject()
{
	const QString fileName = askProjectFileName(this, true);
	if (fileName.isEmpty())
		return;
	lm::ProjectFile project;
	QString error;
	if (!project.read(fileName, &error))
	{
		// CMergeApp::LoadProjectFile
		lm::showError(this, tr("Cannot open file\n%1\n\n%2").arg(QDir::toNativeSeparators(fileName),
			tr("Unknown error opening project file.") + error));
		return;
	}
	if (project.items.isEmpty())
		return;
	const lm::ProjectFileItem &item = project.items.first();
	COptionsMgr *mgr = GetOptionsMgr();
	using Options::Project::Item;
	const auto load = [mgr](Item what) {
		return Options::Project::Get(mgr, Options::Project::Operation::Load, what);
	};

	// the paths as opening the project takes them; upstream leaves them as
	// written here, so a relative one compared against the current folder
	// instead of the project's: corrected
	QStringList paths = item.paths();
	for (QString &path : paths)
		path = lm::ProjectFile::resolvePath(path, fileName);
	bool recurse = m_includeSubfolders->isChecked();
	if (item.subfolders.has_value())
		recurse = *item.subfolders == 1; // GetPaths
	if (load(Item::IncludeSubfolders))
		m_includeSubfolders->setChecked(recurse);
	const bool threeWay = paths.size() == 3;
	const bool readOnly[3] = {
		item.leftReadOnly,
		threeWay ? item.middleReadOnly : item.rightReadOnly,
		threeWay && item.rightReadOnly,
	};
	for (int i = 0; i < 3; ++i)
	{
		m_slots[i].path->setCurrentText(i < 2 || threeWay ? paths.value(i) : QString());
		m_slots[i].readOnly->setChecked(readOnly[i]);
	}
	if (load(Item::FileFilter) && item.filter.has_value())
		m_filterCombo->setMask(*item.filter, false);
	// the window and the table's layout come in whatever the page says
	if (item.windowType.has_value())
		m_windowType = *item.windowType;
	if (item.tableDelimiter.has_value())
		m_tableDelimiter = *item.tableDelimiter;
	if (item.tableQuote.has_value())
		m_tableQuote = *item.tableQuote;
	if (item.tableAllowNewLinesInQuotes.has_value())
		m_tableAllowNewlines = *item.tableAllowNewLinesInQuotes;
	if (load(Item::CompareOptions))
	{
		m_ignoreWhite = item.ignoreWhite.value_or(m_ignoreWhite);
		m_ignoreBlankLines = item.ignoreBlankLines.value_or(m_ignoreBlankLines);
		m_ignoreCase = item.ignoreCase.value_or(m_ignoreCase);
		m_ignoreEol = item.ignoreEol.value_or(m_ignoreEol);
		m_ignoreNumbers = item.ignoreNumbers.value_or(m_ignoreNumbers);
		m_ignoreCodepage = item.ignoreCodepage.value_or(m_ignoreCodepage);
		m_ignoreMissingTrailingEol = item.ignoreMissingTrailingEol.value_or(m_ignoreMissingTrailingEol);
		m_ignoreLineBreaks = item.ignoreLineBreaks.value_or(m_ignoreLineBreaks);
		m_filterCommentsLines = item.filterCommentsLines.value_or(m_filterCommentsLines);
		m_compareMethod = item.compareMethod.value_or(m_compareMethod);
	}
	if (load(Item::HiddenItems) && !item.hiddenItems.isEmpty())
		m_hiddenItems = item.hiddenItems;
	verifyPaths();
	lm::showInformation(this, tr("Project file loaded."));
}

void NewComparisonView::saveProject()
{
	const QString fileName = askProjectFileName(this, false);
	if (fileName.isEmpty())
		return;
	COptionsMgr *mgr = GetOptionsMgr();
	using Options::Project::Item;
	const auto save = [mgr](Item what) {
		return Options::Project::Get(mgr, Options::Project::Operation::Save, what);
	};
	lm::ProjectFileItem item;
	item.saveFilter = save(Item::FileFilter);
	item.saveSubfolders = save(Item::IncludeSubfolders);
	item.saveCompareOptions = save(Item::CompareOptions);
	item.saveHiddenItems = save(Item::HiddenItems);

	QString path[3];
	for (int i = 0; i < 3; ++i)
		path[i] = m_slots[i].path->currentText().trimmed();
	if (!path[0].isEmpty())
	{
		item.left = path[0];
		item.hasLeft = true;
		item.leftReadOnly = m_slots[0].readOnly->isChecked();
	}
	if (!m_descriptions[0].isEmpty())
		item.leftDesc = m_descriptions[0];
	if (path[2].isEmpty())
	{
		if (!path[1].isEmpty())
		{
			item.right = path[1];
			item.hasRight = true;
			item.rightReadOnly = m_slots[1].readOnly->isChecked();
		}
		if (!m_descriptions[1].isEmpty())
			item.rightDesc = m_descriptions[1];
	}
	else
	{
		if (!path[1].isEmpty())
		{
			item.middle = path[1];
			item.hasMiddle = true;
			item.middleReadOnly = m_slots[1].readOnly->isChecked();
		}
		item.right = path[2];
		item.hasRight = true;
		item.rightReadOnly = m_slots[2].readOnly->isChecked();
		if (!m_descriptions[1].isEmpty())
			item.middleDesc = m_descriptions[1];
		if (!m_descriptions[2].isEmpty())
			item.rightDesc = m_descriptions[2];
	}
	QString filter = m_filterCombo->mask();
	if (item.saveFilter && !filter.isEmpty())
	{
		// without the prefix of a filter's name
		const QString prefix = QStringLiteral("[F] ");
		if (filter.startsWith(prefix))
			filter.remove(0, prefix.length());
		while (!filter.isEmpty() && filter.front().isSpace())
			filter.remove(0, 1);
		item.filter = filter;
	}
	if (item.saveSubfolders)
		item.subfolders = m_includeSubfolders->isChecked() ? 1 : 0;
	if (m_windowType != -1)
		item.windowType = m_windowType;
	if (m_windowType == 2) // table
	{
		item.tableDelimiter = m_tableDelimiter;
		item.tableQuote = m_tableQuote;
		item.tableAllowNewLinesInQuotes = m_tableAllowNewlines;
	}
	if (item.saveCompareOptions)
	{
		item.ignoreWhite = m_ignoreWhite;
		item.ignoreBlankLines = m_ignoreBlankLines;
		item.ignoreCase = m_ignoreCase;
		item.ignoreEol = m_ignoreEol;
		item.ignoreNumbers = m_ignoreNumbers;
		item.ignoreCodepage = m_ignoreCodepage;
		item.ignoreMissingTrailingEol = m_ignoreMissingTrailingEol;
		item.ignoreLineBreaks = m_ignoreLineBreaks;
		item.filterCommentsLines = m_filterCommentsLines;
		item.compareMethod = m_compareMethod;
	}
	if (item.saveHiddenItems)
		item.hiddenItems = m_hiddenItems;

	lm::ProjectFile project;
	project.items.append(item);
	QString error;
	if (!project.save(fileName, &error))
	{
		// CMergeApp::SaveProjectFile
		lm::showError(this, tr("Cannot open file\n%1\n\n%2").arg(QDir::toNativeSeparators(fileName),
			tr("Unknown error saving project file.") + error));
		return;
	}
	lm::showInformation(this, tr("Project file saved."));
}

void NewComparisonView::prefill(const Prefill &state)
{
	for (int i = 0; i < 3; ++i)
	{
		m_slots[i].path->setCurrentText(state.paths.value(i));
		m_slots[i].readOnly->setChecked(state.readOnly.value(i, false));
		m_descriptions[i] = state.descriptions.value(i);
	}
	// the comparison's own, over the saved option (FFILEOPEN_PROJECT)
	m_includeSubfolders->setChecked(state.recursive);
	m_filterCombo->setMask(state.filter, false);
	m_windowType = state.windowType;
	m_tableDelimiter = state.tableDelimiter;
	m_tableQuote = state.tableQuote;
	m_tableAllowNewlines = state.tableAllowNewlines;
	m_hiddenItems = state.hiddenItems;
	verifyPaths();
}

QStringList NewComparisonView::pathsForTest() const
{
	QStringList paths;
	for (const Slot &slot : m_slots)
		paths.append(slot.path->currentText());
	return paths;
}

QList<bool> NewComparisonView::readOnlyForTest() const
{
	QList<bool> readOnly;
	for (const Slot &slot : m_slots)
		readOnly.append(slot.readOnly->isChecked());
	return readOnly;
}

bool NewComparisonView::includeSubfoldersForTest() const
{
	return m_includeSubfolders->isChecked();
}
