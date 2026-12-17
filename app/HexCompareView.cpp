// SPDX-License-Identifier: GPL-3.0-or-later
#include "Translations.h"
#include "HexCompareView.h"

#include <QAction>
#include <QFile>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QLabel>
#include <QPainter>
#include <QSaveFile>
#include <QScrollBar>
#include <QSettings>
#include <QSplitter>
#include <QToolBar>
#include <QVBoxLayout>

#include "FilepathEdit.h"
#include "HexView.h"
#include "Icons.h"
#include "MessageBoxes.h"
#include "SandboxAccess.h"
#include "Settings.h"
#include "NewComparisonView.h"
#include "Theme.h"

/** The first part of the editor's status bar: the caret's offset and
    bits on the left, the values there on the right. When they do not fit,
    the bits go first, then the offset, as upstream's set_wnd_title cuts
    them. */
class HexStatusPosition : public QWidget
{
public:
	explicit HexStatusPosition(QWidget *parent) : QWidget(parent)
	{
		setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
	}

	void setTexts(const QString &position, const QString &bits, const QString &values)
	{
		m_position = position;
		m_bits = bits;
		m_values = values;
		updateGeometry();
		update();
	}

	/** The left text as shown at the current width. */
	QString shownLeft() const
	{
		const QFontMetrics metrics(font());
		const QString full = joined(m_position, m_bits);
		const int gap = metrics.horizontalAdvance(QStringLiteral("   "));
		const int values = m_values.isEmpty() ? 0 : gap + metrics.horizontalAdvance(m_values);
		if (metrics.horizontalAdvance(full) + values <= width())
			return full;
		if (width() < metrics.horizontalAdvance(full) - metrics.horizontalAdvance(m_position) + values)
			return QString();
		return m_position;
	}

	QString text() const { return joined(m_position, m_bits) + QStringLiteral(" | ") + m_values; }

	QSize sizeHint() const override
	{
		const QFontMetrics metrics(font());
		return QSize(metrics.horizontalAdvance(text()), metrics.height());
	}

	QSize minimumSizeHint() const override
	{
		return QSize(0, QFontMetrics(font()).height());
	}

protected:
	void paintEvent(QPaintEvent *) override
	{
		QPainter painter(this);
		painter.setPen(palette().color(QPalette::WindowText));
		painter.drawText(rect(), Qt::AlignLeft | Qt::AlignVCenter, shownLeft());
		painter.drawText(rect(), Qt::AlignRight | Qt::AlignVCenter, m_values);
	}

private:
	static QString joined(const QString &position, const QString &bits)
	{
		return bits.isEmpty() ? position : position + QStringLiteral("   ") + bits;
	}

	QString m_position;
	QString m_bits;
	QString m_values;
};

HexCompareView::HexCompareView(QWidget *parent)
	: QWidget(parent)
	, m_history(new HexUndoHistory(this))
{
	auto *layout = new QVBoxLayout(this);
	layout->setContentsMargins(0, 0, 0, 0);
	layout->setSpacing(0);

	auto *toolbar = new QToolBar(this);
	toolbar->setIconSize(QSize(16, 16));
	toolbar->setToolButtonStyle(Qt::ToolButtonIconOnly);
	// the shortcuts live on the main window's menu; the toolbar only
	// mentions them in tooltips
	const auto addToolAction = [this, toolbar](lm::Icon icon, const char *source,
		const QKeySequence &shortcut, auto slot) -> QAction * {
		QAction *action = lm::addToolbarAction(toolbar, icon, staticMetaObject, source, shortcut);
		connect(action, &QAction::triggered, this, slot);
		return action;
	};
	addToolAction(lm::Icon::FirstDiff, QT_TR_NOOP("First Difference"),
		QKeySequence(Qt::ALT | Qt::Key_Home), [this]() { gotoFirstDiff(); });
	addToolAction(lm::Icon::PrevDiff, QT_TR_NOOP("Previous Difference"),
		QKeySequence(Qt::ALT | Qt::Key_Up), [this]() { gotoPrevDiff(); });
	addToolAction(lm::Icon::NextDiff, QT_TR_NOOP("Next Difference"),
		QKeySequence(Qt::ALT | Qt::Key_Down), [this]() { gotoNextDiff(); });
	addToolAction(lm::Icon::LastDiff, QT_TR_NOOP("Last Difference"),
		QKeySequence(Qt::ALT | Qt::Key_End), [this]() { gotoLastDiff(); });
	toolbar->addSeparator();
	addToolAction(lm::Icon::CopyRight, QT_TR_NOOP("Copy to Right"),
		QKeySequence(Qt::ALT | Qt::Key_Right), [this]() { copyToRight(); });
	addToolAction(lm::Icon::CopyLeft, QT_TR_NOOP("Copy to Left"),
		QKeySequence(Qt::ALT | Qt::Key_Left), [this]() { copyToLeft(); });
	// WinMerge's copy-and-advance buttons are here too, always disabled
	// (OnUpdateL2RNext and OnUpdateR2LNext enable nothing)
	toolbar->addSeparator();
	addToolAction(lm::Icon::CopyRightNext, QT_TR_NOOP("Copy to Right and Advance"),
		QKeySequence(Qt::CTRL | Qt::ALT | Qt::Key_Right), []() {})->setEnabled(false);
	addToolAction(lm::Icon::CopyLeftNext, QT_TR_NOOP("Copy to Left and Advance"),
		QKeySequence(Qt::CTRL | Qt::ALT | Qt::Key_Left), []() {})->setEnabled(false);
	toolbar->addSeparator();
	addToolAction(lm::Icon::CopyAllRight, QT_TR_NOOP("Copy All to Right"), QKeySequence(),
		[this]() { copyAllToRight(); });
	addToolAction(lm::Icon::CopyAllLeft, QT_TR_NOOP("Copy All to Left"), QKeySequence(),
		[this]() { copyAllToLeft(); });
	toolbar->addSeparator();
	m_actUndo = addToolAction(lm::Icon::Undo, QT_TR_NOOP("Undo"),
		QKeySequence(QKeySequence::Undo), [this]() { undo(); });
	m_actRedo = addToolAction(lm::Icon::Redo, QT_TR_NOOP("Redo"),
		QKeySequence(QKeySequence::Redo), [this]() { redo(); });
	toolbar->addSeparator();
	addToolAction(lm::Icon::Refresh, QT_TR_NOOP("Recompare"), QKeySequence(Qt::Key_F5),
		[this]() { refreshByUser(); });
	m_actSave = addToolAction(lm::Icon::Save, QT_TR_NOOP("Save"),
		QKeySequence(QKeySequence::Save), [this]() {
			QString error;
			if (!saveModified(&error) && !error.isEmpty())
				lm::showError(this, error);
		});
	layout->addWidget(toolbar);
	connect(lm::UiTranslations::instance(), &lm::UiTranslations::languageChanged, this, [this]() {
		for (int pane = 0; pane < m_paneCount; ++pane)
		{
			updateHeader(pane);
			updateStatus(pane);
		}
	});

	m_splitter = new QSplitter(Qt::Horizontal, this);
	m_splitter->setChildrenCollapsible(false);
	for (int i = 0; i < 3; ++i)
	{
		auto *column = new QWidget(this);
		m_columns[i] = column;
		auto *columnLayout = new QVBoxLayout(column);
		columnLayout->setContentsMargins(0, 0, 0, 0);
		columnLayout->setSpacing(0);
		// upstream's path bar (CEditorFilePathBar) over each pane
		m_headers[i] = new FilepathEdit(column);
		columnLayout->addWidget(m_headers[i]);
		connect(m_headers[i], &FilepathEdit::focusedIn, this, [this, i]() { setActivePane(i); });
		connect(m_headers[i], &FilepathEdit::captionChanged, this, [this, i](const QString &text) {
			// SetDescription and UpdateHeaderPath
			m_headerTexts[i].clear();
			setSideDescription(i, text);
			m_panes[i]->setFocus();
			emit pathsChanged();
		});
		connect(m_headers[i], &FilepathEdit::fileSelected, this,
			[this, i](const QString &path, const QString &description) {
				if (!changeFile(i, path, description))
					return;
				m_panes[i]->setFocus();
				// the clipboard's file is not a recent one
				if (description.isEmpty())
					NewComparisonView::rememberPaths({ path });
			});
		connect(m_headers[i], &FilepathEdit::editEnded, this, [this, i]() { m_panes[i]->setFocus(); });
		m_panes[i] = new HexView(column);
		m_panes[i]->setUndoHistory(m_history);
		columnLayout->addWidget(m_panes[i], 1);

		// the editor's status bar (CreateHexWndStatusBar): what is at the
		// caret, then the character set and mode, then the size
		m_statusBars[i] = new QWidget(column);
		auto *status = new QHBoxLayout(m_statusBars[i]);
		status->setContentsMargins(6, 2, 6, 2);
		status->setSpacing(12);
		m_statusPosition[i] = new HexStatusPosition(m_statusBars[i]);
		m_statusMode[i] = new QLabel(m_statusBars[i]);
		m_statusSize[i] = new QLabel(m_statusBars[i]);
		for (QLabel *label : { m_statusMode[i], m_statusSize[i] })
			label->setAlignment(Qt::AlignCenter);
		status->addWidget(m_statusPosition[i], 1);
		status->addWidget(m_statusMode[i]);
		status->addWidget(m_statusSize[i]);
		columnLayout->addWidget(m_statusBars[i]);
		m_splitter->addWidget(column);
		if (i == 2)
			column->setVisible(false);

		connect(m_panes[i], &HexView::statusChanged, this, [this, i]() {
			updateStatus(i);
			updateHeader(i);
			updateActions();
		});
		connect(m_panes[i], &HexView::dataEdited, this, [this]() {
			updateLastCompareResult();
			for (int p = 0; p < m_paneCount; ++p)
				updateHeader(p);
			updateActions();
		});
		connect(m_panes[i], &HexView::focused, this, [this, i]() { setActivePane(i); });
		connect(m_panes[i], &HexView::scrolled, this, [this, i]() { syncScroll(i); });
	}
	layout->addWidget(m_splitter, 1);

	FilepathEdit::addEditPathShortcut(this, [this]() { editActivePanePath(); });

	connect(m_history, &HexUndoHistory::changed, this, &HexCompareView::updateActions);
	connect(lm::Theme::instance(), &lm::Theme::changed, this, &HexCompareView::applyTheme);
	applyTheme();
}

HexCompareView::~HexCompareView() = default;

bool HexCompareView::loadPane(int pane, const QString &path, QString *error)
{
	QByteArray data;
	if (!path.isEmpty())
	{
		QFile file(path);
		if (!file.open(QIODevice::ReadOnly))
		{
			if (error != nullptr)
				*error = tr("cannot open %1").arg(path);
			return false;
		}
		data = file.readAll();
		m_stamps[pane] = lm::fileStamp(path);
	}
	m_paths[pane] = path;
	m_history->clear(m_panes[pane]);
	m_panes[pane]->setData(data);
	return true;
}

bool HexCompareView::compare(const QStringList &paths, QString *error)
{
	if (paths.size() != 2 && paths.size() != 3)
	{
		if (error != nullptr)
			*error = tr("expected 2 or 3 files");
		return false;
	}
	m_paneCount = static_cast<int>(paths.size());
	m_columns[2]->setVisible(m_paneCount == 3);
	// upstream's frame tells the editors of each other: the middle pane
	// of three is compared with both sides, a side with the middle
	if (m_paneCount == 2)
	{
		m_panes[0]->setSiblings(m_panes[1]);
		m_panes[1]->setSiblings(m_panes[0]);
	}
	else
	{
		m_panes[0]->setSiblings(m_panes[1]);
		m_panes[1]->setSiblings(m_panes[0], m_panes[2]);
		m_panes[2]->setSiblings(m_panes[1]);
	}
	for (int i = 0; i < m_paneCount; ++i)
	{
		if (!loadPane(i, paths.at(i), error))
			return false;
	}
	m_history->clear();
	updateLastCompareResult();
	for (int i = 0; i < m_paneCount; ++i)
	{
		updateHeader(i);
		updateStatus(i);
	}
	setActivePane(0);
	updateActions();
	return true;
}

QStringList HexCompareView::paths() const
{
	QStringList list;
	for (int i = 0; i < m_paneCount; ++i)
		list << m_paths[i];
	return list;
}

QString HexCompareView::tabTitle() const
{
	const auto name = [this](int side) {
		if (!m_descriptions[side].isEmpty())
			return m_descriptions[side];
		return m_paths[side].isEmpty() ? untitledName(side) : QFileInfo(m_paths[side]).fileName();
	};
	QStringList names;
	for (int i = 0; i < m_paneCount; ++i)
		names << name(i);
	return names.join(QString::fromUtf8(" \xE2\x86\x94 "));
}

void HexCompareView::setSideDescription(int side, const QString &description)
{
	if (side < 0 || side >= 3)
		return;
	m_descriptions[side] = description;
	updateHeader(side);
}

void HexCompareView::setReadOnlySides(const QList<bool> &readOnly)
{
	for (int i = 0; i < m_paneCount; ++i)
		m_panes[i]->setReadOnly(readOnly.value(i, false));
}

bool HexCompareView::isSideReadOnly(int side) const
{
	return side >= 0 && side < m_paneCount && m_panes[side]->isReadOnly();
}

bool HexCompareView::isModified() const
{
	for (int i = 0; i < m_paneCount; ++i)
		if (m_panes[i]->isModified())
			return true;
	return false;
}

/** Upstream's UpdateLastCompareResult: whether the panes hold the same
    bytes, the length first. */
void HexCompareView::updateLastCompareResult()
{
	bool diff = false;
	for (int i = 1; i < m_paneCount && !diff; ++i)
		diff = m_panes[i]->data() != m_panes[0]->data();
	m_hasDiff = diff;
}

void HexCompareView::setActivePane(int pane)
{
	if (pane < 0 || pane >= m_paneCount)
		return;
	m_activePane = pane;
	for (int i = 0; i < m_paneCount; ++i)
		updateHeader(i);
}

HexView *HexCompareView::activeView() const
{
	return m_panes[m_activePane];
}

void HexCompareView::syncScroll(int pane)
{
	// upstream's frame keeps the panes' scroll bars together
	if (m_syncing)
		return;
	m_syncing = true;
	for (int i = 0; i < m_paneCount; ++i)
	{
		if (i == pane)
			continue;
		m_panes[i]->verticalScrollBar()->setValue(m_panes[pane]->verticalScrollBar()->value());
		m_panes[i]->horizontalScrollBar()->setValue(m_panes[pane]->horizontalScrollBar()->value());
	}
	m_syncing = false;
}

// --- the Merge menu ---------------------------------------------------------

void HexCompareView::gotoFirstDiff()
{
	activeView()->selectNextDiff(true);
}

void HexCompareView::gotoNextDiff()
{
	activeView()->selectNextDiff(false);
}

void HexCompareView::gotoPrevDiff()
{
	activeView()->selectPrevDiff(false);
}

void HexCompareView::gotoLastDiff()
{
	activeView()->selectPrevDiff(true);
}

void HexCompareView::copyToRight()
{
	const int target = qMin(m_activePane + 1, m_paneCount - 1);
	m_panes[target]->copySelectionFrom(m_panes[target - 1]);
}

void HexCompareView::copyToLeft()
{
	const int target = qMax(m_activePane - 1, 0);
	m_panes[target]->copySelectionFrom(m_panes[target + 1]);
}

void HexCompareView::copyAllToRight()
{
	const int target = qMin(m_activePane + 1, m_paneCount - 1);
	if (m_panes[target]->isReadOnly() || !lm::askCopyAllDiffs(this))
		return;
	m_panes[target]->copyAllFrom(m_panes[target - 1]);
}

void HexCompareView::copyAllToLeft()
{
	const int target = qMax(m_activePane - 1, 0);
	if (m_panes[target]->isReadOnly() || !lm::askCopyAllDiffs(this))
		return;
	m_panes[target]->copyAllFrom(m_panes[target + 1]);
}

void HexCompareView::undo()
{
	m_history->undo();
}

void HexCompareView::redo()
{
	m_history->redo();
}

bool HexCompareView::canUndo() const
{
	return m_history->canUndo();
}

bool HexCompareView::canRedo() const
{
	return m_history->canRedo();
}

void HexCompareView::selectAll()
{
	activeView()->selectAll();
}

void HexCompareView::showFind()
{
	activeView()->showFind();
}

void HexCompareView::showReplace()
{
	activeView()->showReplace();
}

void HexCompareView::showGoTo()
{
	activeView()->showGoTo();
}

void HexCompareView::findRepeat(bool backward)
{
	if (backward)
		activeView()->findPrevious();
	else
		activeView()->findNext();
}

bool HexCompareView::activePaneEditable() const
{
	return !activeView()->isReadOnly();
}

void HexCompareView::focusNextPane()
{
	m_panes[(m_activePane + 1) % m_paneCount]->setFocus();
}

void HexCompareView::zoomIn()
{
	for (int i = 0; i < m_paneCount; ++i)
		m_panes[i]->zoom(1);
}

void HexCompareView::zoomOut()
{
	for (int i = 0; i < m_paneCount; ++i)
		m_panes[i]->zoom(-1);
}

void HexCompareView::zoomReset()
{
	for (int i = 0; i < m_paneCount; ++i)
		m_panes[i]->zoom(0);
}

// --- files ------------------------------------------------------------------

void HexCompareView::refreshByUser()
{
	updateLastCompareResult();
	emit rescanned();
}

bool HexCompareView::changeFile(int pane, const QString &path, const QString &description)
{
	if (pane < 0 || pane >= m_paneCount)
		return false;
	if (m_savePrompt && !m_savePrompt())
		return false;
	const bool readOnly = m_panes[pane]->isReadOnly();
	QString error;
	if (!loadPane(pane, path, &error))
	{
		// upstream's Try: the system's reason
		QFile probe(path);
		const bool opened = probe.open(QIODevice::ReadOnly);
		lm::showError(this, opened || probe.errorString().isEmpty() ? error : probe.errorString());
		return false;
	}
	m_panes[pane]->setReadOnly(readOnly);
	m_descriptions[pane] = description;
	updateLastCompareResult();
	updateHeader(pane);
	updateStatus(pane);
	updateActions();
	emit pathsChanged();
	return true;
}

/** A pane without a file: upstream's "Untitled" description. */
QString HexCompareView::untitledName(int pane) const
{
	if (pane == 0)
		return tr("Untitled Left");
	if (pane == 1 && m_paneCount == 3)
		return tr("Untitled Middle");
	return tr("Untitled Right");
}

void HexCompareView::editActivePanePath()
{
	m_headers[m_activePane]->editPath();
}

bool HexCompareView::reload(QString *error)
{
	for (int i = 0; i < m_paneCount; ++i)
	{
		if (!m_paths[i].isEmpty() && !QFileInfo(m_paths[i]).isReadable())
		{
			if (error != nullptr)
				*error = tr("cannot open %1").arg(m_paths[i]);
			return false;
		}
	}
	const int active = m_activePane;
	for (int i = 0; i < m_paneCount; ++i)
	{
		const bool readOnly = m_panes[i]->isReadOnly();
		if (!loadPane(i, m_paths[i], error))
			return false;
		m_panes[i]->setReadOnly(readOnly);
	}
	m_history->clear();
	updateLastCompareResult();
	for (int i = 0; i < m_paneCount; ++i)
		updateHeader(i);
	m_panes[active]->setFocus();
	updateActions();
	return true;
}

QString HexCompareView::changedPathOnDisk() const
{
	for (int i = 0; i < m_paneCount; ++i)
		if (!m_paths[i].isEmpty()
			&& lm::fileChangedOnDisk(m_paths[i], m_stamps[i]) == lm::FileChange::Changed)
			return m_paths[i];
	return QString();
}

/** Upstream's DoFileSave: writing over a file another application changed
    asks first, a backup comes first when the option asks for one, and the
    data goes through an intermediate file. */
bool HexCompareView::savePane(int pane, QString *error)
{
	HexView *view = m_panes[pane];
	if (!view->isModified())
		return true;
	// an untitled pane asks for a name on its first save
	if (m_paths[pane].isEmpty())
	{
		const QString chosen = lm::askSaveAsPath(this, tr("Save As"));
		if (chosen.isEmpty())
		{
			if (error != nullptr)
				*error = tr("save canceled");
			return false;
		}
		m_paths[pane] = chosen;
		emit pathsChanged();
	}
	if (lm::fileChangedOnDisk(m_paths[pane], m_stamps[pane]) == lm::FileChange::Changed
		&& !lm::askOverwriteChangedFile(this, m_paths[pane]))
		return true;
	// the command line's output path takes what is saved, and the pane
	// goes on with it once written (m_strSaveAsPath)
	const QString path = m_saveAsPath.isEmpty() ? m_paths[pane] : m_saveAsPath;
	const QDateTime originalTime = lm::timeToPreserve(path);
	if (!lm::createBackup(this, false, path))
	{
		if (error != nullptr)
			*error = tr("save canceled");
		return false;
	}
	QSaveFile file(path);
	// in the App Sandbox, a file the user picked alone, in a folder that
	// takes no other file: written in place
	file.setDirectWriteFallback(lm::inAppSandbox());
	if (!file.open(QIODevice::WriteOnly) || file.write(view->data()) != view->length()
		|| !file.commit())
	{
		if (error != nullptr)
			*error = tr("cannot write %1").arg(path);
		return false;
	}
	lm::restoreFileTime(path, originalTime);
	if (path != m_paths[pane])
	{
		m_paths[pane] = path;
		emit pathsChanged();
	}
	m_stamps[pane] = lm::fileStamp(path);
	view->setSavePoint();
	updateHeader(pane);
	return true;
}

bool HexCompareView::saveModified(QString *error)
{
	bool saved = false;
	for (int i = 0; i < m_paneCount; ++i)
	{
		if (!m_panes[i]->isModified())
			continue;
		if (!savePane(i, error))
			return false;
		saved = true;
	}
	if (saved)
	{
		updateLastCompareResult();
		updateActions();
		emit fileSaved(paths(), diffCount());
	}
	return true;
}

// --- the frame --------------------------------------------------------------

/** Upstream's UpdateHeaderPath: the description, or the file; "* " while
    the pane holds unsaved changes. */
void HexCompareView::updateHeader(int pane)
{
	// upstream's UpdateHeaderPath: the description, or the path
	QString text = m_descriptions[pane].isEmpty() ? m_paths[pane] : m_descriptions[pane];
	if (text.isEmpty())
		text = untitledName(pane);
	if (m_panes[pane]->isModified())
		text.prepend(QStringLiteral("* "));
	// only when it changes: what the bar shows otherwise (a recent file
	// not found) stays until then
	if (text != m_headerTexts[pane])
	{
		m_headerTexts[pane] = text;
		m_headers[pane]->setOriginalText(text);
	}
	m_headers[pane]->setPath(m_paths[pane]);
	m_headers[pane]->setActive(pane == m_activePane);
}

void HexCompareView::updateStatus(int pane)
{
	const HexView *view = m_panes[pane];
	m_statusPosition[pane]->setTexts(view->statusPositionText(), view->statusBitsText(),
		view->statusValuesText());
	m_statusMode[pane]->setText(view->statusModeText());
	m_statusSize[pane]->setText(view->statusSizeText());
}

QString HexCompareView::statusTextForTest(int side) const
{
	return QStringList{ m_statusPosition[side]->text(), m_statusMode[side]->text(),
		m_statusSize[side]->text() }.join(QStringLiteral(" | "));
}

void HexCompareView::updateActions()
{
	if (m_actUndo != nullptr)
		m_actUndo->setEnabled(m_history->canUndo());
	if (m_actRedo != nullptr)
		m_actRedo->setEnabled(m_history->canRedo());
	const bool modified = isModified();
	if (m_actSave != nullptr)
		m_actSave->setEnabled(modified);
	if (modified != m_wasModified)
	{
		m_wasModified = modified;
		emit modifiedChanged(modified);
	}
}

void HexCompareView::applyTheme()
{
	const bool dark = lm::Theme::instance()->dark();
	const QString style = dark
		? QStringLiteral("QWidget { background: #2c2c2c; color: #b8b8b8; }")
		: QStringLiteral("QWidget { background: #ececec; color: #303030; }");
	for (int i = 0; i < 3; ++i)
	{
		m_statusBars[i]->setStyleSheet(style);
		updateHeader(i);
		m_panes[i]->viewport()->update();
	}
	lm::applyToolbarTheme(this);
}
