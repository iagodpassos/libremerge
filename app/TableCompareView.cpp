// SPDX-License-Identifier: GPL-3.0-or-later
#include "pch.h"

#include "TableCompareView.h"

#include <climits>

#include <QClipboard>

#include <set>

#include <QAbstractTableModel>
#include <QAction>
#include <QApplication>
#include <QFile>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QGuiApplication>
#include <QHeaderView>
#include <QLabel>
#include <QMenu>
#include <QPainter>
#include <QPaintEvent>
#include <QPlainTextEdit>
#include <QScrollBar>
#include <QSettings>
#include <QStyledItemDelegate>
#include <QTextLayout>
#include <QTableView>
#include <QTimer>
#include <QTemporaryFile>
#include <QToolBar>
#include <QVBoxLayout>

#include "DisplayFilterBar.h"
#include "FilepathEdit.h"
#include "FileFilters.h"
#include "FileOps.h"
#include "Icons.h"
#include "LineFilterMenu.h"
#include "MessageBoxes.h"
#include "Settings.h"
#include "NewComparisonView.h"
#include "OptionsDialog.h"
#include "OptionsFont.h"
#include "TableFiles.h"
#include "Theme.h"
#include "SyntaxColors.h"

// engine
#include "DiffWrapper.h"
#include "DiffList.h"
#include "AutoMerge.h"
#include "DiffTextEdit.h"
#include "EngineOptions.h"
#include "FileTransform.h"
#include "FilterEngine/FilterExpression.h"
#include "FilterEngine/ILineDataProvider.h"
#include "LineFilterHelper.h"
#include "LineFiltersList.h"
#include "Logger.h"
#include "OptionsDef.h"
#include "OptionsMgr.h"
#include "PathContext.h"
#include "SubstitutionFiltersList.h"
#include "UnicodeString.h"
#include "UniFile.h"
#include "codepage_detect.h"
#include "unicoder.h"

namespace
{

/** Split one line into its cells by the side's delimiter, honoring its
    quote character (a doubled one escapes it). */
QStringList splitRow(const QString &line, const lm::TableProps &props)
{
	const QChar quote = props.quote;
	QStringList cells;
	QString cell;
	bool quoted = false;
	for (int i = 0; i < line.size(); ++i)
	{
		const QChar c = line.at(i);
		if (quoted)
		{
			if (c == quote)
			{
				if (i + 1 < line.size() && line.at(i + 1) == quote)
				{
					cell.append(quote);
					++i;
				}
				else
					quoted = false;
			}
			else
				cell.append(c);
		}
		else if (!quote.isNull() && c == quote && cell.isEmpty())
			quoted = true;
		else if (!props.delimiter.isNull() && c == props.delimiter)
		{
			cells.append(cell);
			cell.clear();
		}
		else
			cell.append(c);
	}
	cells.append(cell);
	return cells;
}

quint64 cellKey(int row, int column)
{
	return (static_cast<quint64>(static_cast<quint32>(row)) << 32)
		| static_cast<quint32>(column);
}

/** A row's header tells whether hidden rows follow the row. */
constexpr int kBoundaryRole = Qt::UserRole + 1;
/** ... and whether the side has no row there (LF_GHOST). */
constexpr int kGhostRole = Qt::UserRole + 3;

int rawCellCount(const QString &line, const lm::TableProps &props);

/** Where a cell's text sits in its line, quotes and all, the delimiters
    outside quotes parting the cells as rawCell reads them: from its first
    character to past its last; -1 for a cell the line does not have. */
std::pair<int, int> rawCellSpan(const QString &line, const lm::TableProps &props, int column)
{
	int current = 0;
	int start = 0;
	bool quoted = false;
	for (int i = 0; i < line.size(); ++i)
	{
		const QChar c = line.at(i);
		if (!props.quote.isNull() && c == props.quote)
			quoted = !quoted;
		else if (!quoted && !props.delimiter.isNull() && c == props.delimiter)
		{
			if (current == column)
				return { start, i };
			++current;
			start = i + 1;
		}
	}
	return current == column ? std::pair<int, int>{ start, static_cast<int>(line.size()) }
		: std::pair<int, int>{ -1, -1 };
}

/** A line with one of its cells written anew: the cells a short line
    lacks up to it are added, empty. */
QString withCell(const QString &line, const lm::TableProps &props, int column, const QString &raw)
{
	const auto [start, end] = rawCellSpan(line, props, column);
	if (start >= 0)
		return QString(line).replace(start, end - start, raw);
	if (props.delimiter.isNull())
		return line;
	const int cells = rawCellCount(line, props);
	return line + QString(column - cells + 1, props.delimiter) + raw;
}

/** A cell's value as the file writes it: within the quote character when
    it holds the delimiter, the quote character (doubled inside) or a line
    break, or when the cell it replaces was quoted. */
QString rawValue(const QString &value, const lm::TableProps &props, bool quoted)
{
	const QChar quote = props.quote;
	if (quote.isNull())
		return value;
	if (!quoted && !value.contains(quote) && !value.contains(QLatin1Char('\n'))
		&& !value.contains(QLatin1Char('\r'))
		&& (props.delimiter.isNull() || !value.contains(props.delimiter)))
		return value;
	QString inner = value;
	inner.replace(quote, QString(2, quote));
	return quote + inner + quote;
}

/** A cell as the editor shows it: its text as the line has it, quotes
    and all, upstream's table being its text (line breaks as "\n"). */
QString rawCellText(const QString &line, const lm::TableProps &props, int column);

/** A row's text parted into rows where a line break ends one: outside a
    quote, or at any line break when quotes do not hold them (as the file
    reads, JoinLinesForTableEditingMode). */
QStringList splitRecords(const QString &text, const lm::TableProps &props)
{
	const bool joinLines = props.allowNewlinesInQuotes && !props.quote.isNull();
	QStringList records;
	QString current;
	bool quoted = false;
	for (const QChar c : text)
	{
		if (!props.quote.isNull() && c == props.quote)
			quoted = !quoted;
		if (c == QLatin1Char('\n') && !(joinLines && quoted))
		{
			records.append(current);
			current.clear();
			continue;
		}
		current.append(c);
	}
	records.append(current);
	return records;
}

/** The role a cell's edit comes in with a join: a list of its text and
    -1 (Backspace at its start) or 1 (Delete at its end). */
constexpr int kJoinEditRole = Qt::UserRole + 2;

/** The editor of a cell: upstream's table is its text editor, where a
    line break or the delimiter typed parts the row or the cell, and
    Backspace and Delete at a cell's ends join it to the one before or
    after. Enter ends the edit, as in a grid; Shift+Enter and Alt+Enter
    type the line break. */
class CellDelegate : public QStyledItemDelegate
{
public:
	using QStyledItemDelegate::QStyledItemDelegate;

	/** Wrap Lines in a table (OPT_WORDWRAP_TABLE): a cell's text wraps at
	    its column's width, at a word's end where it can and in the middle
	    of one that does not fit, as CCrystalParser::WrapLine breaks it
	    (Qt's own item text breaks at words only). */
	void setWrapLines(bool on) { m_wrap = on; }

	void paint(QPainter *painter, const QStyleOptionViewItem &option,
		const QModelIndex &index) const override
	{
		if (!m_wrap)
		{
			QStyledItemDelegate::paint(painter, option, index);
			return;
		}
		QStyleOptionViewItem item = option;
		initStyleOption(&item, index);
		const QString text = item.text;
		item.text.clear();
		const QWidget *widget = item.widget;
		QStyle *style = widget != nullptr ? widget->style() : QApplication::style();
		// the cell as Qt draws it, without its text
		style->drawControl(QStyle::CE_ItemViewItem, &item, painter, widget);
		if (text.isEmpty())
			return;
		const int margin = style->pixelMetric(QStyle::PM_FocusFrameHMargin, nullptr, widget) + 1;
		const QRect area = style->subElementRect(QStyle::SE_ItemViewItemText, &item, widget)
			.adjusted(margin, 0, -margin, 0);
		const QPalette::ColorGroup group = !(item.state & QStyle::State_Enabled)
			? QPalette::Disabled
			: (item.state & QStyle::State_Active) ? QPalette::Normal : QPalette::Inactive;
		painter->save();
		painter->setFont(item.font);
		painter->setPen(item.palette.color(group, (item.state & QStyle::State_Selected)
			? QPalette::HighlightedText : QPalette::Text));
		painter->setClipRect(item.rect);
		// from the row's first line down, as upstream's text lays a row out:
		// the first line where a row of one line has its text
		int base = item.rect.height();
		if (const auto *table = qobject_cast<const QTableView *>(widget))
			base = table->verticalHeader()->defaultSectionSize();
		const qreal first = qMax(0.0, (base - QFontMetricsF(item.font).height()) / 2.0);
		QTextOption wrap((item.displayAlignment & Qt::AlignHorizontal_Mask) | Qt::AlignTop);
		wrap.setWrapMode(QTextOption::WrapAtWordBoundaryOrAnywhere);
		painter->drawText(QRectF(area.left(), item.rect.top() + first, area.width(),
			item.rect.height() - first), text, wrap);
		painter->restore();
	}

	QWidget *createEditor(QWidget *parent, const QStyleOptionViewItem &,
		const QModelIndex &) const override
	{
		auto *editor = new QPlainTextEdit(parent);
		editor->setObjectName(QStringLiteral("cellEditor"));
		editor->setFrameShape(QFrame::NoFrame);
		editor->setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
		editor->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
		// wrapped as the cell shows it
		editor->setLineWrapMode(m_wrap ? QPlainTextEdit::WidgetWidth : QPlainTextEdit::NoWrap);
		editor->setWordWrapMode(QTextOption::WrapAtWordBoundaryOrAnywhere);
		editor->installEventFilter(const_cast<CellDelegate *>(this));
		return editor;
	}

	void setEditorData(QWidget *editor, const QModelIndex &index) const override
	{
		if (auto *text = qobject_cast<QPlainTextEdit *>(editor))
		{
			text->setPlainText(index.data(Qt::EditRole).toString());
			text->moveCursor(QTextCursor::End);
			return;
		}
		QStyledItemDelegate::setEditorData(editor, index);
	}

	void setModelData(QWidget *editor, QAbstractItemModel *model,
		const QModelIndex &index) const override
	{
		if (auto *text = qobject_cast<QPlainTextEdit *>(editor))
		{
			const int join = text->property("lmJoin").toInt();
			if (join != 0)
				model->setData(index, QVariantList{ text->toPlainText(), join }, kJoinEditRole);
			else
				model->setData(index, text->toPlainText(), Qt::EditRole);
			return;
		}
		QStyledItemDelegate::setModelData(editor, model, index);
	}

protected:
	bool eventFilter(QObject *object, QEvent *event) override
	{
		auto *text = qobject_cast<QPlainTextEdit *>(object);
		if (text != nullptr && event->type() == QEvent::KeyPress)
		{
			auto *key = static_cast<QKeyEvent *>(event);
			const QTextCursor cursor = text->textCursor();
			const bool enter = key->key() == Qt::Key_Return || key->key() == Qt::Key_Enter;
			if (enter && (key->modifiers() & (Qt::ShiftModifier | Qt::AltModifier)))
			{
				text->insertPlainText(QStringLiteral("\n"));
				return true;
			}
			if (enter)
			{
				emit commitData(text);
				emit closeEditor(text, QAbstractItemDelegate::NoHint);
				return true;
			}
			const bool atStart = !cursor.hasSelection() && cursor.position() == 0;
			const bool atEnd = !cursor.hasSelection()
				&& cursor.position() == text->document()->characterCount() - 1;
			if ((key->key() == Qt::Key_Backspace && atStart)
				|| (key->key() == Qt::Key_Delete && atEnd))
			{
				text->setProperty("lmJoin", key->key() == Qt::Key_Backspace ? -1 : 1);
				emit commitData(text);
				emit closeEditor(text, QAbstractItemDelegate::NoHint);
				return true;
			}
		}
		return QStyledItemDelegate::eventFilter(object, event);
	}

private:
	bool m_wrap = false;
};

/** The rows a cell's text takes in a width, wrapped as CellDelegate draws
    it: a row for each of its own lines and more where a line is wider. */
int wrappedLines(const QString &text, qreal width, const QFont &font)
{
	const QFontMetricsF metrics(font);
	int rows = 0;
	for (const QString &line : text.split(QLatin1Char('\n')))
	{
		if (width <= 0 || metrics.horizontalAdvance(line) <= width)
		{
			++rows;
			continue;
		}
		QTextLayout layout(line, font);
		QTextOption option;
		option.setWrapMode(QTextOption::WrapAtWordBoundaryOrAnywhere);
		layout.setTextOption(option);
		layout.beginLayout();
		int count = 0;
		for (QTextLine row = layout.createLine(); row.isValid(); row = layout.createLine())
		{
			row.setLineWidth(width);
			++count;
		}
		layout.endLayout();
		rows += qMax(1, count);
	}
	return qMax(1, rows);
}

/** The grid of a side, with a rule under each row that hidden rows
    follow: upstream's editor draws its boundary line there, in the colour
    of the text and from the margin on (CCrystalTextView's
    DrawBoundaryLine). */
class RuledTableView : public QTableView
{
public:
	using QTableView::QTableView;

	/** CCrystalTextView::SetGhostLineStyle, as the text panes have it:
	    upstream's table is its text view. */
	void setGhostLineStyle(int style)
	{
		if (style == m_ghostLineStyle)
			return;
		m_ghostLineStyle = style;
		viewport()->update();
	}
	int ghostLineStyle() const { return m_ghostLineStyle; }

protected:
	void paintEvent(QPaintEvent *event) override
	{
		QTableView::paintEvent(event);
		const QAbstractItemModel *rows = model();
		if (rows == nullptr || rows->rowCount() == 0)
			return;
		// the rows in what is being painted; none when it starts under
		// the last one
		const int first = rowAt(event->rect().top());
		int last = rowAt(event->rect().bottom());
		if (first < 0)
			return;
		if (last < 0)
			last = rows->rowCount() - 1;
		QPainter painter(viewport());
		if (m_ghostLineStyle == 1)
		{
			// DrawSingleLine's hatch over a ghost row, the whole of it,
			// fixed to the table as it scrolls
			const QPoint origin(columnViewportPosition(0), rowViewportPosition(0));
			const int step = std::max(8, fontMetrics().height() / 2);
			for (int row = first; row <= last; ++row)
			{
				if (!rows->headerData(row, Qt::Vertical, kGhostRole).toBool())
					continue;
				const QVariant background = rows->index(row, 0).data(Qt::BackgroundRole);
				lm::drawHatch(painter, QRect(0, rowViewportPosition(row), viewport()->width(),
						rowHeight(row)),
					lm::ghostHatchColor(background.isValid() ? background.value<QColor>() : QColor()),
					origin, step);
			}
		}
		painter.setPen(palette().color(QPalette::Text));
		for (int row = first; row <= last; ++row)
		{
			if (!rows->headerData(row, Qt::Vertical, kBoundaryRole).toBool())
				continue;
			const int y = rowViewportPosition(row) + rowHeight(row) - 1;
			painter.drawLine(0, y, viewport()->width(), y);
		}
	}

private:
	int m_ghostLineStyle = 0;
};

/** The margin's part of that rule. */
class RuledRowHeader : public QHeaderView
{
public:
	explicit RuledRowHeader(QWidget *parent)
		: QHeaderView(Qt::Vertical, parent)
	{
		// as a table view sets up the header it makes for itself
		setSectionsClickable(true);
		setHighlightSections(true);
	}

protected:
	void paintSection(QPainter *painter, const QRect &rect, int logicalIndex) const override
	{
		painter->save();
		QHeaderView::paintSection(painter, rect, logicalIndex);
		painter->restore();
		if (model() == nullptr
			|| !model()->headerData(logicalIndex, Qt::Vertical, kBoundaryRole).toBool())
			return;
		painter->save();
		painter->setPen(palette().color(QPalette::Text));
		painter->drawLine(rect.left(), rect.bottom(), rect.right(), rect.bottom());
		painter->restore();
	}
};

/** A cell of a line the way upstream's table reads it for a filter
    (CCrystalTextBuffer::GetColumnCount and GetCellText): the delimiters
    outside quotes part the cells, and a cell keeps the quotes it is
    written with. */
/** A cell's text as the grid shows it: a line break kept from the file,
    whatever its kind, starts a line of the cell. */
QString displayText(const QString &cell)
{
	if (!cell.contains(QLatin1Char('\r')))
		return cell;
	QString text = cell;
	text.replace(QStringLiteral("\r\n"), QStringLiteral("\n"));
	text.replace(QLatin1Char('\r'), QLatin1Char('\n'));
	return text;
}

QString rawCellText(const QString &line, const lm::TableProps &props, int column)
{
	const auto [start, end] = rawCellSpan(line, props, column);
	return start < 0 ? QString() : displayText(line.mid(start, end - start));
}

int rawCellCount(const QString &line, const lm::TableProps &props)
{
	int count = 1;
	bool quoted = false;
	for (const QChar c : line)
	{
		if (!props.quote.isNull() && c == props.quote)
			quoted = !quoted;
		else if (!quoted && !props.delimiter.isNull() && c == props.delimiter)
			++count;
	}
	return count;
}

QString rawCell(const QString &line, const lm::TableProps &props, int column)
{
	QString cell;
	int current = 0;
	bool quoted = false;
	const bool delimiter = !props.delimiter.isNull();
	for (int i = 0; i < line.size() && current <= column; ++i)
	{
		const QChar c = line.at(i);
		if (current == column && (quoted || !delimiter || c != props.delimiter))
			cell.append(c);
		if (!props.quote.isNull() && c == props.quote)
			quoted = !quoted;
		else if (!quoted && delimiter && c == props.delimiter)
			++current;
	}
	return cell;
}

} // namespace

/**
 * What a line filter expression asks about the rows (CMergeDoc as an
 * ILineDataProvider, its buffers in table mode): the view rows of both
 * sides, ghost rows included, with the flags upstream's buffers carry
 * and the cells of a row for its columns.
 */
class TableCompareView::LineProvider : public ILineDataProvider
{
public:
	explicit LineProvider(const TableCompareView *view)
		: m_view(view)
	{
		const int rows = static_cast<int>(view->m_viewToReal[0].size());
		m_sides = view->m_paneCount;
		for (int side = 0; side < m_sides; ++side)
		{
			m_flags[side].assign(rows, 0);
			m_realIndex[side].assign(rows, 0);
			int real = 0;
			for (int row = 0; row < rows; ++row)
			{
				// (a ghost row counts as the real row that follows it)
				m_realIndex[side][row] = real;
				if (view->m_viewToReal[side].value(row, -1) < 0)
					m_flags[side][row] |= LF_GHOST;
				else
					++real;
			}
			m_realCount[side] = real;
		}
		// the difference flags, as PrimeTextBuffers sets them
		for (const Block &block : view->m_blocks)
			for (int side = 0; side < m_sides; ++side)
			{
				unsigned threeWay = 0;
				if (block.op == OP_1STONLY)
					threeWay = LF_DIFF_1STONLY;
				else if (block.op == OP_2NDONLY)
					threeWay = LF_DIFF_2NDONLY;
				else if (block.op == OP_3RDONLY)
					threeWay = LF_DIFF_3RDONLY;
				for (int row = block.viewBegin; row <= block.viewEnd && row < rows; ++row)
				{
					unsigned &flags = m_flags[side][row];
					flags |= threeWay;
					if (block.trivial)
						flags |= LF_TRIVIAL;
					else if (!(flags & LF_GHOST))
						flags |= LF_DIFF;
				}
			}
	}

	int GetLineCount() const override
	{
		return static_cast<int>(m_flags[0].size());
	}
	std::string GetLine(int pane, int lineIndex) const override
	{
		return line(pane, lineIndex).toStdString();
	}
	int GetColumnCount(int pane, int lineIndex) const override
	{
		return valid(pane, lineIndex)
			? rawCellCount(line(pane, lineIndex), m_view->m_sides[pane].props) : 1;
	}
	std::string GetColumn(int pane, int lineIndex, int columnIndex) const override
	{
		return rawCell(line(pane, lineIndex), m_view->m_sides[pane].props,
			columnIndex).toStdString();
	}
	/** CMergeDoc::GetColumns: the cells asked for, joined by the side's
	    delimiter (a ColumnRange of a filter). */
	std::string GetColumns(int pane, int lineIndex, const std::vector<int> &columns) const override
	{
		if (!valid(pane, lineIndex))
			return std::string();
		const lm::TableProps &props = m_view->m_sides[pane].props;
		const QString text = line(pane, lineIndex);
		QStringList cells;
		for (const int column : columns)
			cells.append(rawCell(text, props, column));
		return cells.join(props.delimiter.isNull() ? QString() : QString(props.delimiter))
			.toStdString();
	}
	int GetRealLineNumber(int pane, int lineIndex) const override
	{
		return valid(pane, lineIndex) ? m_realIndex[pane][lineIndex] : 0;
	}
	unsigned GetLineFlags(int pane, int lineIndex) const override
	{
		return valid(pane, lineIndex) ? m_flags[pane][lineIndex] : 0;
	}
	unsigned GetLineEol(int pane, int lineIndex) const override
	{
		if (!valid(pane, lineIndex))
			return EOL_NONE;
		// the row's ending, the file's unless its rows end in more than
		// one way; the last row has none when the file ends without one
		const Side &side = m_view->m_sides[pane];
		const int real = m_realIndex[pane][lineIndex];
		if (!side.hadFinalEol && real == m_realCount[pane] - 1)
			return EOL_NONE;
		const QString eol = m_view->rowEol(pane, real);
		if (eol == QStringLiteral("\r\n"))
			return EOL_CRLF;
		return eol == QStringLiteral("\r") ? EOL_CR : EOL_LF;
	}

private:
	bool valid(int pane, int lineIndex) const
	{
		return pane >= 0 && pane < m_sides && lineIndex >= 0
			&& lineIndex < static_cast<int>(m_flags[pane].size());
	}
	/** The row's line as the file has it, empty for a ghost row. */
	QString line(int pane, int lineIndex) const
	{
		if (!valid(pane, lineIndex))
			return QString();
		const int real = m_view->m_viewToReal[pane].value(lineIndex, -1);
		return real >= 0 && real < m_view->m_sides[pane].rawLines.size()
			? m_view->m_sides[pane].rawLines.at(real) : QString();
	}

	const TableCompareView *m_view;
	int m_sides = 2;
	std::vector<unsigned> m_flags[3];
	std::vector<int> m_realIndex[3];
	int m_realCount[3] = {};
};

/** Read-only model over one side's aligned rows. */
class TableSideModel : public QAbstractTableModel
{
public:
	TableSideModel(TableCompareView *view, int side)
		: QAbstractTableModel(view), m_view(view), m_side(side) {}

	int rowCount(const QModelIndex &parent = {}) const override
	{
		// the rows on show: not the header's, not the ones a display
		// filter hides
		return parent.isValid() ? 0 : static_cast<int>(m_view->m_modelRows.size());
	}

	int columnCount(const QModelIndex &parent = {}) const override
	{
		return parent.isValid() ? 0 : m_columns;
	}

	QVariant data(const QModelIndex &index, int role) const override
	{
		const int viewRow = toViewRow(index.row());
		if (viewRow < 0
			|| viewRow >= m_view->m_viewToReal[m_side].size())
			return {};
		const int real = m_view->m_viewToReal[m_side].at(viewRow);

		// the editor takes the cell as its line has it (upstream's table is
		// its text): quotes and all
		if (role == Qt::EditRole)
		{
			const auto &lines = m_view->m_sides[m_side].rawLines;
			return real >= 0 && real < lines.size()
				? rawCellText(lines.at(real), m_view->m_sides[m_side].props, index.column())
				: QString();
		}
		if (role == Qt::DisplayRole || role == Qt::EditRole)
		{
			if (real < 0)
				return role == Qt::EditRole ? QVariant(QString()) : QVariant();
			const auto &cells = m_view->m_sides[m_side].cells;
			if (real < static_cast<int>(cells.size())
				&& index.column() < cells[real].size())
				return displayText(cells[real].at(index.column()));
			return role == Qt::EditRole ? QVariant(QString()) : QVariant();
		}
		if (role == Qt::BackgroundRole || role == Qt::ForegroundRole)
		{
			// the colors of the scheme, background and text, as the text
			// comparison's lines (GetLineColors2); a text color the scheme
			// leaves none, the table's own
			const bool background = role == Qt::BackgroundRole;
			const lm::DiffColors &C = lm::diffColors();
			const auto pick = [background](const QColor &back, const QColor &text) -> QVariant {
				const QColor &color = background ? back : text;
				return color.isValid() ? QVariant(color) : QVariant();
			};
			if (real < 0)
				return pick(C.diffDeleted, C.diffText);
			for (size_t b = 0; b < m_view->m_blocks.size(); ++b)
			{
				const auto &block = m_view->m_blocks[b];
				if (viewRow < block.viewBegin || viewRow > block.viewEnd)
					continue;
				if (block.trivial)
					return pick(C.trivial, C.trivialText);
				const bool current =
					static_cast<int>(b) == m_view->m_current;
				// the cells' own differences are the differences inside
				// the lines, shown as "View line differences" says
				if (lm::viewLineDifferences()
					&& m_view->m_cellDiffs[m_side].contains(
						cellKey(real, index.column())))
					return current ? pick(C.selWordDiffDeleted, C.selWordDiffText)
						: pick(C.wordDiffDeleted, C.wordDiffText);
				return current ? pick(C.selDiff, C.selDiffText) : pick(C.diff, C.diffText);
			}
			return {};
		}
		return {};
	}

	/** Every cell takes an edit, a filler's too: upstream's table is its
	    text editor, where typing on a filler line makes it a line of the
	    file. */
	Qt::ItemFlags flags(const QModelIndex &index) const override
	{
		return QAbstractTableModel::flags(index) | Qt::ItemIsEditable;
	}

	bool setData(const QModelIndex &index, const QVariant &value, int role) override
	{
		if ((role != Qt::EditRole && role != kJoinEditRole) || !index.isValid())
			return false;
		// once the editor has let go: the edit compares the tables again,
		// and so resets this model
		TableCompareView *view = m_view;
		const int side = m_side;
		const int row = index.row();
		const int column = index.column();
		const QString text = role == kJoinEditRole ? value.toList().value(0).toString()
			: value.toString();
		const int join = role == kJoinEditRole ? value.toList().value(1).toInt() : 0;
		QTimer::singleShot(0, view, [view, side, row, column, text, join]() {
			view->editCell(side, row, column, text, join);
		});
		return true;
	}

	QVariant headerData(int section, Qt::Orientation orientation,
		int role) const override
	{
		if (orientation == Qt::Vertical && role == kBoundaryRole)
			return m_view->endsShownStretch(toViewRow(section));
		if (orientation == Qt::Vertical && role == kGhostRole)
		{
			const int viewRow = toViewRow(section);
			return viewRow >= 0 && viewRow < m_view->m_viewToReal[m_side].size()
				&& m_view->m_viewToReal[m_side].at(viewRow) < 0;
		}
		if (role != Qt::DisplayRole)
			return {};
		if (orientation == Qt::Horizontal)
		{
			if (m_view->m_firstRowIsHeader
				&& !m_view->m_sides[m_side].cells.empty()
				&& section < m_view->m_sides[m_side].cells[0].size())
				return m_view->m_sides[m_side].cells[0].at(section);
			return section + 1;
		}
		// vertical: real row numbers, blank on ghost filler
		const int viewRow = toViewRow(section);
		if (viewRow < 0 || viewRow >= m_view->m_viewToReal[m_side].size())
			return {};
		const int real = m_view->m_viewToReal[m_side].at(viewRow);
		return real < 0 ? QVariant(QStringLiteral(" "))
			: QVariant(real + 1);
	}

	void refresh(int columns)
	{
		beginResetModel();
		m_columns = columns;
		endResetModel();
	}

	/** The backgrounds again, for another current difference: no reset,
	    so the grid keeps its current cell. */
	void recolor()
	{
		if (rowCount() > 0 && m_columns > 0)
			emit dataChanged(index(0, 0), index(rowCount() - 1, m_columns - 1),
				{ Qt::BackgroundRole });
	}

private:
	int toViewRow(int modelRow) const
	{
		return m_view->m_modelRows.value(modelRow, -1);
	}

	TableCompareView *m_view;
	int m_side;
	int m_columns = 0;
};

TableCompareView::~TableCompareView()
{
	// the models read the members, which go before QWidget's destructor
	// hides a view shown as a window, and the grids' headers ask the
	// models for their texts then: the grids let go of the models first
	for (QTableView *table : m_tables)
		table->setModel(nullptr);
}

TableCompareView::TableCompareView(QWidget *parent)
	: QWidget(parent)
	, m_displayFilter(std::make_unique<LineFilterHelper>())
{
	auto *layout = new QVBoxLayout(this);
	m_layout = layout;
	layout->setContentsMargins(0, 0, 0, 0);
	layout->setSpacing(0);

	auto *toolbar = new QToolBar(this);
	toolbar->setIconSize(QSize(16, 16));
	toolbar->setToolButtonStyle(Qt::ToolButtonIconOnly);
	// same toolbar as the text compare (WinMerge's table view is the same
	// editor, so the toolbar is identical there); shortcuts live on the
	// main window's menu and are only mentioned in tooltips
	auto addToolAction = [this, toolbar](lm::Icon icon, const QString &text,
		const QKeySequence &shortcut, auto slot) -> QAction * {
		QAction *action = toolbar->addAction(lm::icon(icon), text);
		action->setData(static_cast<int>(icon)); // re-rendered on theme change
		action->setToolTip(lm::toolTip(text, shortcut));
		connect(action, &QAction::triggered, this, slot);
		return action;
	};
	addToolAction(lm::Icon::FirstDiff, tr("First Difference"),
		QKeySequence(Qt::ALT | Qt::Key_Home), [this]() { gotoFirstDiff(); });
	addToolAction(lm::Icon::PrevDiff, tr("Previous Difference"),
		QKeySequence(Qt::ALT | Qt::Key_Up), [this]() { gotoPrevDiff(); });
	addToolAction(lm::Icon::NextDiff, tr("Next Difference"),
		QKeySequence(Qt::ALT | Qt::Key_Down), [this]() { gotoNextDiff(); });
	addToolAction(lm::Icon::LastDiff, tr("Last Difference"),
		QKeySequence(Qt::ALT | Qt::Key_End), [this]() { gotoLastDiff(); });
	toolbar->addSeparator();
	addToolAction(lm::Icon::CopyRight, tr("Copy to Right"),
		QKeySequence(Qt::ALT | Qt::Key_Right), [this]() { copyToRight(); });
	addToolAction(lm::Icon::CopyLeft, tr("Copy to Left"),
		QKeySequence(Qt::ALT | Qt::Key_Left), [this]() { copyToLeft(); });
	// WinMerge's copy-and-advance buttons (ID_L2RNEXT, ID_R2LNEXT); the
	// table copy already lands on the next difference, as the menu's
	toolbar->addSeparator();
	addToolAction(lm::Icon::CopyRightNext, tr("Copy to Right and Advance"),
		QKeySequence(Qt::CTRL | Qt::ALT | Qt::Key_Right), [this]() { copyToRight(); });
	addToolAction(lm::Icon::CopyLeftNext, tr("Copy to Left and Advance"),
		QKeySequence(Qt::CTRL | Qt::ALT | Qt::Key_Left), [this]() { copyToLeft(); });
	toolbar->addSeparator();
	addToolAction(lm::Icon::CopyAllRight, tr("Copy All to Right"), QKeySequence(),
		[this]() { copyAllToRight(); });
	addToolAction(lm::Icon::CopyAllLeft, tr("Copy All to Left"), QKeySequence(),
		[this]() { copyAllToLeft(); });
	// WinMerge's ID_AUTO_MERGE, in its 3-way toolbars only
	m_autoMergeSeparator = toolbar->addSeparator();
	m_actAutoMerge = addToolAction(lm::Icon::AutoMerge, tr("Auto Merge"),
		QKeySequence(Qt::CTRL | Qt::ALT | Qt::Key_M), [this]() { autoMergeActive(); });
	m_autoMergeSeparator->setVisible(false);
	m_actAutoMerge->setVisible(false);
	toolbar->addSeparator();
	m_actUndo = addToolAction(lm::Icon::Undo, tr("Undo"),
		QKeySequence(QKeySequence::Undo), [this]() { undo(); });
	m_actUndo->setEnabled(false);
	m_actRedo = addToolAction(lm::Icon::Redo, tr("Redo"),
		QKeySequence(QKeySequence::Redo), [this]() { redo(); });
	m_actRedo->setEnabled(false);
	toolbar->addSeparator();
	addToolAction(lm::Icon::Swap, tr("Swap Panes"), QKeySequence(),
		[this]() { swapSides(); });
	addToolAction(lm::Icon::Refresh, tr("Recompare"), QKeySequence(Qt::Key_F5),
		[this]() { refreshByUser(); });
	m_actSave = addToolAction(lm::Icon::Save, tr("Save"),
		QKeySequence(QKeySequence::Save),
		[this]() { QString error; saveModified(&error); });
	m_actSave->setEnabled(false);
	toolbar->addSeparator();
	m_actHeader = addToolAction(lm::Icon::DiffPane,
		tr("First row is the header"), QKeySequence(), [this]() {});
	m_actHeader->setCheckable(true);
	m_actHeader->setChecked(true);
	connect(m_actHeader, &QAction::toggled, this, [this](bool on) {
		m_firstRowIsHeader = on;
		rebuildModel();
	});
	addToolAction(lm::Icon::Find, tr("Open as Text"), QKeySequence(), [this]() {
		emit openAsTextRequested(paths());
	});
	layout->addWidget(toolbar);

	auto *tables = new QHBoxLayout;
	tables->setContentsMargins(0, 0, 0, 0);
	tables->setSpacing(1);
	for (int i = 0; i < 3; ++i)
	{
		// upstream's path bar (CEditorFilePathBar) over each side: the
		// table is its text window in another dress
		m_columns[i] = new QWidget(this);
		auto *column = new QVBoxLayout(m_columns[i]);
		column->setContentsMargins(0, 0, 0, 0);
		column->setSpacing(0);
		m_headers[i] = new FilepathEdit(this);
		column->addWidget(m_headers[i]);
		connect(m_headers[i], &FilepathEdit::focusedIn, this, [this, i]() { setActiveSide(i); });
		connect(m_headers[i], &FilepathEdit::captionChanged, this, [this, i](const QString &text) {
			// SetDescription and UpdateHeaderPath
			setSideDescription(i, text);
			m_tables[i]->setFocus();
			emit pathsChanged();
		});
		connect(m_headers[i], &FilepathEdit::fileSelected, this,
			[this, i](const QString &path, const QString &description) {
				if (!changeFile(i, path, description))
					return;
				m_tables[i]->setFocus();
				// the clipboard's file is not a recent one
				if (description.isEmpty())
					NewComparisonView::rememberPaths({ path });
			});
		connect(m_headers[i], &FilepathEdit::editEnded, this, [this, i]() { m_tables[i]->setFocus(); });

		m_models[i] = new TableSideModel(this, i);
		m_tables[i] = new RuledTableView(this);
		m_tables[i]->setVerticalHeader(new RuledRowHeader(m_tables[i]));
		m_tables[i]->setModel(m_models[i]);
		// a cell edits on F2 or as typing starts (a double click selects
		// the difference, as upstream's does); cells select one by one, for
		// the copies of the selected cells
		m_tables[i]->setItemDelegate(new CellDelegate(m_tables[i]));
		m_tables[i]->setEditTriggers(QAbstractItemView::EditKeyPressed
			| QAbstractItemView::AnyKeyPressed);
		m_tables[i]->setSelectionBehavior(QAbstractItemView::SelectItems);
		m_tables[i]->horizontalHeader()->setDefaultSectionSize(110);
		// a column of another width wraps its cells into other rows
		connect(m_tables[i]->horizontalHeader(), &QHeaderView::sectionResized, this, [this]() {
			if (!m_wrapLines || m_fitPending)
				return;
			m_fitPending = true;
			QTimer::singleShot(0, this, [this]() {
				m_fitPending = false;
				fitRowHeights();
			});
		});
		m_tables[i]->setAlternatingRowColors(false);
		column->addWidget(m_tables[i], 1);
		tables->addWidget(m_columns[i], 1);
		// the other grids follow one that scrolls
		connect(m_tables[i]->verticalScrollBar(), &QScrollBar::valueChanged,
			this, [this, i](int value) {
				if (m_syncing)
					return;
				m_syncing = true;
				for (int other = 0; other < m_paneCount; ++other)
					if (other != i)
						m_tables[other]->verticalScrollBar()->setValue(value);
				m_syncing = false;
			});
		connect(m_tables[i]->horizontalScrollBar(), &QScrollBar::valueChanged,
			this, [this, i](int value) {
				if (m_syncing)
					return;
				m_syncing = true;
				for (int other = 0; other < m_paneCount; ++other)
					if (other != i)
						m_tables[other]->horizontalScrollBar()->setValue(value);
				m_syncing = false;
			});
		connect(m_tables[i], &QTableView::doubleClicked,
			this, [this](const QModelIndex &index) {
				// select the difference under the double-clicked row
				selectDiffAtModelRow(index.row());
			});
		// and a click outside it leaves none current, like OnLButtonUp
		connect(m_tables[i], &QTableView::clicked,
			this, [this](const QModelIndex &index) {
				deselectDiffIfCursorNotInCurrentDiff(index.row());
			});
		// a right click on a cell (OnRButtonDown, OnRButtonUp, OnContextMenu):
		// out of the selection, the current cell goes there and nothing else
		// stays selected
		m_tables[i]->setContextMenuPolicy(Qt::CustomContextMenu);
		connect(m_tables[i], &QWidget::customContextMenuRequested, this,
			[this, i](const QPoint &pos) {
				QTableView *table = m_tables[i];
				const QModelIndex index = table->indexAt(pos);
				setActiveSide(i);
				if (index.isValid())
				{
					if (!table->selectionModel()->isSelected(index))
						table->setCurrentIndex(index);
					deselectDiffIfCursorNotInCurrentDiff(index.row());
				}
				QMenu menu(this);
				buildCellMenu(i, &menu);
				DiffTextEdit::presentMenu(&menu, table->viewport()->mapToGlobal(pos));
			});
		// upstream's menu of a right click on the headers
		QHeaderView *header = m_tables[i]->horizontalHeader();
		header->setContextMenuPolicy(Qt::CustomContextMenu);
		connect(header, &QWidget::customContextMenuRequested, this,
			[this, i, header](const QPoint &pos) {
				QMenu menu(this);
				buildHeaderMenu(i, header->logicalIndexAt(pos), &menu);
				menu.exec(header->mapToGlobal(pos));
			});
	}
	layout->addLayout(tables, 1);
	m_columns[2]->hide(); // until three files are compared
	// the bar of the grid that has the focus highlighted
	connect(qApp, &QApplication::focusChanged, this, [this](QWidget *, QWidget *now) {
		for (int i = 0; i < m_paneCount; ++i)
			if (now == m_tables[i])
				setActiveSide(i);
	});
	FilepathEdit::addEditPathShortcut(this, [this]() { editActivePanePath(); });

	m_status = new QLabel(this);
	m_status->setContentsMargins(6, 3, 6, 3);
	layout->addWidget(m_status);

	applyTheme();
	connect(lm::Theme::instance(), &lm::Theme::changed,
		this, [this]() { applyTheme(); });
	// upstream's table is its text view: the file comparison's font at the
	// zoom, and another one picked with View > Select Font
	applyTextFont();
	connect(lm::FontWatch::instance(), &lm::FontWatch::changed, this,
		[this](lm::FontType type) {
			if (type == lm::FontType::File)
				applyTextFont();
		});
	refreshWrapLines();
}

/** The file comparison's font (OPT_FONT_FILECMP) at the zoom
    (OPT_VIEW_ZOOM), as the text panes have it. */
void TableCompareView::applyTextFont()
{
	setTextFont(lm::zoomedFont(lm::font(lm::FontType::File)));
}

/** The font on the grids, their headers with them, and a row as tall
    as a line of it with the cell's margins. */
void TableCompareView::setTextFont(const QFont &font)
{
	const int rowHeight = QFontMetrics(font).height() + 6;
	for (int i = 0; i < 3; ++i)
	{
		m_tables[i]->setFont(font);
		m_tables[i]->verticalHeader()->setDefaultSectionSize(rowHeight);
	}
	fitRowHeights();
}

/** CMergeEditView::ZoomText, the table's being the text view. */
void TableCompareView::zoomIn()
{
	setTextFont(lm::zoomText(m_tables[0]->font().pointSizeF(), 1));
}

void TableCompareView::zoomOut()
{
	setTextFont(lm::zoomText(m_tables[0]->font().pointSizeF(), -1));
}

void TableCompareView::zoomReset()
{
	setTextFont(lm::zoomText(m_tables[0]->font().pointSizeF(), 0));
}

void TableCompareView::applyTheme()
{
	const bool dark = lm::Theme::instance()->dark();
	// the grids in the color scheme's text colors, as the text panes
	QPalette pal;
	pal.setColor(QPalette::Base, lm::syntaxColor(COLORINDEX_BKGND));
	pal.setColor(QPalette::Text, lm::syntaxColor(COLORINDEX_NORMALTEXT));
	pal.setColor(QPalette::Highlight, lm::syntaxColor(COLORINDEX_SELBKGND));
	pal.setColor(QPalette::HighlightedText, lm::syntaxColor(COLORINDEX_SELTEXT));
	for (QTableView *table : m_tables)
	{
		table->setPalette(pal);
		// RefreshOptions
		static_cast<RuledTableView *>(table)->setGhostLineStyle(lm::diffColors().deletedLineStyle);
	}
	m_status->setStyleSheet(dark
		? QStringLiteral("QLabel { background: #2c2c2c; color: #b8b8b8; }")
		: QStringLiteral("QLabel { background: #ececec; color: #303030; }"));
	lm::applyToolbarTheme(this);
	for (TableSideModel *model : m_models)
		model->refresh(model->columnCount());
	fitRowHeights();
}

bool TableCompareView::compare(const QStringList &paths, QString *error)
{
	if (paths.size() != 2 && paths.size() != 3)
	{
		if (error != nullptr)
			*error = tr("a table comparison takes two or three files");
		return false;
	}
	// each side by the Table options' group its file is in (WinMerge's
	// SetTableProperties), as the files are opened or opened again
	QList<lm::TableProps> props = lm::tablePropertiesOfSides(paths);
	// the command line's, over them (OpenTableFileParams)
	for (lm::TableProps &side : props)
	{
		side.delimiter = m_delimiterOverride.value_or(side.delimiter);
		side.quote = m_quoteOverride.value_or(side.quote);
		side.allowNewlinesInQuotes = m_newlinesOverride.value_or(side.allowNewlinesInQuotes);
	}
	for (int side = 0; side < paths.size(); ++side)
		if (!loadSide(side, paths.at(side), props.at(side), error))
			return false;
	// a third side only for three files (the grid's column with it)
	if (m_paneCount != paths.size())
	{
		m_paneCount = static_cast<int>(paths.size());
		m_columns[2]->setVisible(m_paneCount == 3);
		if (m_paneCount == 2)
		{
			m_sides[2] = Side();
			m_descriptions[2].clear();
		}
		m_activeSide = qMin(m_activeSide, m_paneCount - 1);
	}
	m_autoMergeSeparator->setVisible(m_paneCount == 3);
	m_actAutoMerge->setVisible(m_paneCount == 3);
	clearHistory();

	for (int side = 0; side < m_paneCount; ++side)
	{
		m_sides[side].props = props.at(side);
		m_sides[side].cells.clear();
		for (const QString &line : m_sides[side].rawLines)
			m_sides[side].cells.push_back(splitRow(line, m_sides[side].props));
	}

	suggestIgnoreEol();
	if (!runDiff(error))
		return false;
	setCurrentDiff(-1);
	rebuildModel();
	updateStatus();
	return true;
}

bool TableCompareView::loadSide(int side, const QString &path,
	const lm::TableProps &props, QString *error)
{
	// an empty path is an untitled, empty side, as upstream opens the side
	// an item of a folder comparison is not on
	if (path.isEmpty())
	{
		Side &s = m_sides[side];
		s = Side();
		s.unicoding = ucr::UTF8;
		// upstream's InitNew: one line, without a line ending
		s.hadFinalEol = false;
		return true;
	}
	// taken before the content: a change made while reading shows later
	const lm::FileStamp stamp = lm::fileStamp(path);
	UniMemFile file;
	if (!file.OpenReadOnly(path.toStdString()))
	{
		if (error != nullptr)
			*error = tr("cannot open %1").arg(path);
		return false;
	}
	file.ReadBom();
	// FileLocationGuessEncodings and LoadFromFile: a file without a BOM
	// reads in the codepage guessed for it (valid UTF-8 as UTF-8, the
	// others in the default codepage unless detected otherwise)
	if (file.GetUnicoding() == ucr::NONE)
		file.SetCodepage(codepage_detect::Guess(path.toStdString(),
			lm::codepageDetection()).m_codepage);

	Side &s = m_sides[side];
	s.path = path;
	s.stamp = stamp;
	s.unicoding = file.GetUnicoding();
	s.codepage = file.GetCodepage();
	s.bom = file.HasBom();
	s.rawLines.clear();
	s.rowEols.clear();
	s.cells.clear();

	int crlf = 0, lf = 0, cr = 0;
	String line, eol;
	bool lossy = false;
	bool lastHadEol = true;
	// CCrystalTextBuffer::JoinLinesForTableEditingMode: while a quote is
	// open at the end of a line, the next line goes on the same row, the
	// line break kept in it
	const bool joinLines = props.allowNewlinesInQuotes && !props.quote.isNull();
	bool inQuote = false;
	QString pendingEol;
	while (file.ReadString(line, eol, &lossy))
	{
		const QString text =
			QString::fromUtf8(line.data(), static_cast<int>(line.size()));
		// a row ends as its last line does
		if (inQuote)
		{
			s.rawLines.last().append(pendingEol + text);
			s.rowEols.last() = QString::fromStdString(eol);
		}
		else
		{
			s.rawLines.append(text);
			s.rowEols.append(QString::fromStdString(eol));
		}
		if (joinLines)
		{
			for (const QChar c : text)
				if (c == props.quote)
					inQuote = !inQuote;
			pendingEol = QString::fromStdString(eol);
		}
		if (eol == "\r\n") ++crlf;
		else if (eol == "\n") ++lf;
		else if (eol == "\r") ++cr;
		lastHadEol = !eol.empty();
	}
	file.Close();

	s.hadFinalEol = s.rawLines.isEmpty() ? false : lastHadEol;
	s.mixedEol = (crlf > 0) + (lf > 0) + (cr > 0) > 1;
	if (crlf >= lf && crlf >= cr && crlf > 0)
		s.eol = QStringLiteral("\r\n");
	else if (cr > lf)
		s.eol = QStringLiteral("\r");
	else
		s.eol = QStringLiteral("\n");
	s.modified = false;
	return true;
}

void TableCompareView::setTableOverrides(std::optional<QChar> delimiter,
	std::optional<QChar> quote, std::optional<bool> allowNewlinesInQuotes)
{
	m_delimiterOverride = delimiter;
	m_quoteOverride = quote;
	m_newlinesOverride = allowNewlinesInQuotes;
}

QString TableCompareView::rowEol(int side, int row) const
{
	// its own in a file of mixed endings, and in every file with
	// Preserve original EOL on
	const Side &s = m_sides[side];
	if ((s.mixedEol || lm::allowMixedEol()) && row >= 0 && row < s.rowEols.size()
		&& !s.rowEols.at(row).isEmpty())
		return s.rowEols.at(row);
	return s.eol;
}

/** As in the text compare (FileCompareView::suggestIgnoreEol): with
    neither "Ignore carriage return differences" nor "Preserve original
    EOL" on, files that end their lines in different ways bring up
    upstream's question first. */
void TableCompareView::suggestIgnoreEol()
{
	if (m_ignoreEol || lm::currentDiffOptions().bIgnoreEol || lm::allowMixedEol())
		return;
	const auto style = [this](int side) {
		return m_sides[side].mixedEol ? QStringLiteral("mixed") : m_sides[side].eol;
	};
	bool differ = false;
	for (int side = 1; side < m_paneCount; ++side)
		differ = differ || style(side) != style(0);
	bool remembered = false;
	if (!differ || !lm::askSuggestIgnoreEol(this, &remembered))
		return;
	m_ignoreEol = true;
	if (remembered)
		if (COptionsMgr *mgr = GetOptionsMgr())
			mgr->SaveOption(OPT_CMP_IGNORE_EOL, true);
}

bool TableCompareView::runDiff(QString *error)
{
	// in the temp folder of Options > System
	QTemporaryFile temp[3];
	for (QTemporaryFile &file : temp)
		file.setFileTemplate(lm::tempPath() + QStringLiteral("/lm_XXXXXX"));
	PathContext paths;
	paths.SetSize(m_paneCount);
	for (int i = 0; i < m_paneCount; ++i)
	{
		if (!temp[i].open())
		{
			if (error != nullptr)
				*error = tr("cannot create temporary file");
			return false;
		}
		// every row goes with its line ending, as the text compare hands
		// its lines (the last row's only when the file ends with one); the
		// line breaks inside a row go escaped, so that a row stays one line
		// (DiffTextBuffer's SaveToFile for a table's temporary file)
		const Side &s = m_sides[i];
		QStringList rows = s.rawLines;
		if (m_sides[i].props.allowNewlinesInQuotes)
			for (QString &row : rows)
			{
				row.replace(QChar(0x1b), QStringLiteral("\x1b\x1b"));
				row.replace(QLatin1Char('\r'), QStringLiteral("\x1br"));
				row.replace(QLatin1Char('\n'), QStringLiteral("\x1bn"));
			}
		QByteArray bytes;
		for (int k = 0; k < rows.size(); ++k)
		{
			bytes += rows.at(k).toUtf8();
			if (k + 1 < rows.size() || s.hadFinalEol)
				bytes += rowEol(i, k).toUtf8();
		}
		temp[i].write(bytes);
		temp[i].flush();
		paths.SetPath(i, temp[i].fileName().toStdString(), false);
	}

	CDiffWrapper wrapper;
	DIFFOPTIONS options = lm::currentDiffOptions();
	if (m_ignoreEol)
		options.bIgnoreEol = true;
	DiffList diffList;
	wrapper.SetCreateDiffList(&diffList);
	// CMergeDoc::Rescan: the plugins as the options have them, over the
	// document's own temporary files, which the prediffer may overwrite;
	// its line expressions read each side by that side's table layout
	wrapper.EnablePlugins(GetOptionsMgr()->GetBool(OPT_PLUGINS_ENABLED));
	wrapper.SetPaths(paths, true);
	const PrediffingInfo prediffer(m_prediffPipeline.toStdString());
	wrapper.SetPrediffer(&prediffer);
	const AligningInfo aligner(m_alignPipeline.toStdString());
	wrapper.SetAligner(&aligner);
	for (int i = 0; i < m_paneCount; ++i)
		wrapper.SetTableProps(i, lm::engineTableProps(m_sides[i].props));
	wrapper.SetOptions(&options);
	// the line and substitution filters, and the language "Ignore comment
	// differences" goes by, as in the text compare (WinMerge's table is the
	// same document)
	if (auto filterList = lm::currentLineFilters())
		wrapper.SetFilterList(filterList);
	if (auto substitutions = lm::currentSubstitutionFilters())
		wrapper.SetSubstitutionList(substitutions);
	wrapper.SetFilterCommentsSourceDef(
		QFileInfo(m_sides[0].path).suffix().toLower().toStdString());
	if (!wrapper.RunFileDiff())
	{
		if (error != nullptr)
			*error = tr("the diff engine failed");
		return false;
	}

	m_blocks.clear();
	m_curCell = CurrentCell();
	m_diffCount = 0;
	for (int i = 0; i < diffList.GetSize(); ++i)
	{
		DIFFRANGE dr;
		diffList.GetDiff(i, dr);
		Block block{};
		for (int side = 0; side < m_paneCount; ++side)
		{
			block.begin[side] = dr.begin[side];
			block.end[side] = dr.end[side];
		}
		block.trivial = (dr.op == OP_TRIVIAL);
		block.op = dr.op;
		if (!block.trivial)
			++m_diffCount;
		m_blocks.push_back(block);
	}
	computeCellDiffs();
	return true;
}

QList<int> TableCompareView::diffRowsForTest() const
{
	QList<int> rows;
	for (const Block &block : m_blocks)
		if (!block.trivial)
			for (int row = block.viewBegin; row <= block.viewEnd; ++row)
				rows.append(row);
	return rows;
}

void TableCompareView::rebuildModel()
{
	// ghost-aligned view rows, same layout rules as the text panes
	for (QList<int> &rows : m_viewToReal)
		rows.clear();
	int realPos[3] = {};
	int viewPos = 0;
	for (Block &block : m_blocks)
	{
		const int commonLen = qMax(0, block.begin[0] - realPos[0]);
		for (int side = 0; side < m_paneCount; ++side)
			for (int k = 0; k < commonLen
				&& realPos[side] < m_sides[side].rawLines.size(); ++k)
				m_viewToReal[side].append(realPos[side]++);
		viewPos += commonLen;

		int maxLen = 0;
		for (int side = 0; side < m_paneCount; ++side)
			maxLen = qMax(maxLen, block.end[side] - block.begin[side] + 1);
		block.viewBegin = viewPos;
		block.viewEnd = viewPos + maxLen - 1;
		for (int side = 0; side < m_paneCount; ++side)
		{
			const int len = qMax(0, block.end[side] - block.begin[side] + 1);
			for (int k = 0; k < len; ++k)
				m_viewToReal[side].append(realPos[side]++);
			for (int k = len; k < maxLen; ++k)
				m_viewToReal[side].append(-1);
		}
		viewPos += maxLen;
	}
	int totalRows = 0;
	for (int side = 0; side < m_paneCount; ++side)
	{
		while (realPos[side] < m_sides[side].rawLines.size())
			m_viewToReal[side].append(realPos[side]++);
		totalRows = qMax(totalRows, static_cast<int>(m_viewToReal[side].size()));
	}
	for (int side = 0; side < m_paneCount; ++side)
		while (m_viewToReal[side].size() < totalRows)
			m_viewToReal[side].append(-1);

	// upstream's Rescan hides the lines once the buffers are primed; the
	// header's row is shown as the header whatever the filter makes of it
	hideLines();
	m_modelRows.clear();
	for (int row = m_firstRowIsHeader ? 1 : 0; row < totalRows; ++row)
		if (row >= m_hiddenRows.size() || !m_hiddenRows.at(row))
			m_modelRows.append(row);

	int columns = 1;
	for (int side = 0; side < m_paneCount; ++side)
		for (const QStringList &row : m_sides[side].cells)
			columns = qMax(columns, static_cast<int>(row.size()));
	for (int side = 0; side < m_paneCount; ++side)
		m_models[side]->refresh(columns);
	fitRowHeights();
}

/** Upstream's table draws the line breaks a quoted cell keeps as lines of
    its row, and with Wrap Lines the rows a cell's text wraps into at its
    column's width (CCrystalParser::WrapLine, nMaxBreaks over the cells):
    such a row is as tall as its cell of the most lines, on both sides, so
    that the rows stay side by side. */
void TableCompareView::fitRowHeights()
{
	const int base = m_tables[0]->verticalHeader()->defaultSectionSize();
	const int lineSpacing = m_tables[0]->fontMetrics().lineSpacing();
	// the width a cell's text has: its column's, less the item's margins
	QStyle *style = m_tables[0]->style();
	const int margin = 2 * (style->pixelMetric(QStyle::PM_FocusFrameHMargin, nullptr, m_tables[0]) + 1);
	for (int modelRow = 0; modelRow < m_modelRows.size(); ++modelRow)
	{
		const int viewRow = m_modelRows.at(modelRow);
		int lines = 1;
		for (int side = 0; side < m_paneCount; ++side)
		{
			const int real = m_viewToReal[side].value(viewRow, -1);
			if (real < 0 || real >= static_cast<int>(m_sides[side].cells.size()))
				continue;
			const QString &row = m_sides[side].rawLines.value(real);
			if (!m_wrapLines && !row.contains(QLatin1Char('\n')) && !row.contains(QLatin1Char('\r')))
				continue;
			const QStringList &cells = m_sides[side].cells[real];
			for (int column = 0; column < cells.size(); ++column)
			{
				const QString text = displayText(cells.at(column));
				lines = qMax(lines, m_wrapLines
					? wrappedLines(text, m_tables[side]->columnWidth(column) - margin,
						m_tables[side]->font())
					: static_cast<int>(text.count(QLatin1Char('\n'))) + 1);
			}
		}
		const int height = base + (lines - 1) * lineSpacing;
		for (int side = 0; side < m_paneCount; ++side)
		{
			QHeaderView *header = m_tables[side]->verticalHeader();
			if (header->sectionSize(modelRow) != height)
				header->resizeSection(modelRow, height);
		}
	}
}

void TableCompareView::refreshWrapLines()
{
	COptionsMgr *mgr = GetOptionsMgr();
	const bool wrap = mgr != nullptr && mgr->GetBool(OPT_WORDWRAP_TABLE);
	if (wrap == m_wrapLines)
		return;
	m_wrapLines = wrap;
	for (QTableView *table : m_tables)
	{
		if (auto *delegate = dynamic_cast<CellDelegate *>(table->itemDelegate()))
			delegate->setWrapLines(wrap);
		table->viewport()->update();
	}
	fitRowHeights();
}

/** CMergeDoc::HideLines, its display filter part: a row the filter's
    expression does not hold for is hidden on both sides. Nothing is
    hidden without a filter, or by one that does not parse. */
void TableCompareView::hideLines()
{
	m_hiddenRows.clear();
	if (!lm::lineFilterHides(m_displayFilter.get()))
		return;
	QList<lm::ComparedFile> files;
	for (int pane = 0; pane < m_paneCount; ++pane)
	{
		const Side &side = m_sides[pane];
		files.append({ side.path, side.unicoding, side.codepage, side.bom });
	}
	int ignored = 0;
	for (const Block &block : m_blocks)
		if (block.trivial)
			++ignored;
	m_hiddenRows = lm::linesHiddenByFilter(m_displayFilter.get(), LineProvider(this), files,
		m_diffCount, ignored);
}

/** A shown row with a hidden one right after it. */
bool TableCompareView::endsShownStretch(int viewRow) const
{
	return viewRow >= 0 && viewRow + 1 < m_hiddenRows.size() && !m_hiddenRows.at(viewRow)
		&& m_hiddenRows.at(viewRow + 1);
}

/** CMergeEditView::IsDiffFiltered: every row of the difference is
    hidden. */
bool TableCompareView::blockFiltered(int blockIndex) const
{
	if (m_hiddenRows.isEmpty())
		return false;
	const Block &block = m_blocks[blockIndex];
	for (int row = block.viewBegin; row <= block.viewEnd; ++row)
		if (row >= m_hiddenRows.size() || !m_hiddenRows.at(row))
			return false;
	return true;
}

/** CMergeDoc::HasInvisibleLines over every difference there is to copy:
    one of them has a hidden row. */
bool TableCompareView::hasInvisibleLines(int firstDiff, int lastDiff) const
{
	for (int b = qMax(0, firstDiff);
		b <= lastDiff && b < static_cast<int>(m_blocks.size()); ++b)
	{
		const Block &block = m_blocks[b];
		if (block.trivial)
			continue;
		for (int row = block.viewBegin; row <= block.viewEnd; ++row)
			if (row < m_hiddenRows.size() && m_hiddenRows.at(row))
				return true;
	}
	return false;
}

/** The grid's row for a view row: its own when it shows, else the first
    one that shows after it, or the last. */
int TableCompareView::modelRowOf(int viewRow) const
{
	if (m_modelRows.isEmpty())
		return -1;
	const auto at = std::lower_bound(m_modelRows.cbegin(), m_modelRows.cend(), viewRow);
	return at == m_modelRows.cend() ? static_cast<int>(m_modelRows.size()) - 1
		: static_cast<int>(at - m_modelRows.cbegin());
}

QStringList TableCompareView::shownRowsForTest(int side) const
{
	QStringList rows;
	for (const int viewRow : m_modelRows)
	{
		const int real = m_viewToReal[side].value(viewRow, -1);
		rows.append(real >= 0 && real < m_sides[side].rawLines.size()
			? m_sides[side].rawLines.at(real) : QString());
	}
	return rows;
}

bool TableCompareView::cellDiffersForTest(int side, int modelRow, int column) const
{
	if (side < 0 || side >= m_paneCount)
		return false;
	const int real = m_viewToReal[side].value(m_modelRows.value(modelRow, -1), -1);
	return real >= 0 && m_cellDiffs[side].contains(cellKey(real, column));
}

QString TableCompareView::displayFilter() const
{
	return QString::fromStdString(m_displayFilter->GetStringOrExpression());
}

void TableCompareView::ensureFilterBar()
{
	if (m_filterBar != nullptr)
		return;
	m_filterBar = new DisplayFilterBar(DisplayFilterBar::Lines, this);
	// under the toolbar, above the grids
	m_layout->insertWidget(1, m_filterBar);
	connect(m_filterBar, &DisplayFilterBar::applyRequested, this,
		&TableCompareView::applyDisplayFilter);
	connect(m_filterBar, &DisplayFilterBar::closeRequested, this,
		&TableCompareView::closeDisplayFilterBar);
}

/** CMergeEditFrame::HideFilterBar: the bar goes away; the filter it
    applied stays in use. */
void TableCompareView::hideFilterBar()
{
	if (m_filterBar == nullptr)
		return;
	m_filterBar->hide();
	m_filterBar->deleteLater(); // it may be the one asking
	m_filterBar = nullptr;
}

/** CMergeEditFrame::OnDisplayFilterBarClose. */
void TableCompareView::closeDisplayFilterBar()
{
	hideFilterBar();
	m_tables[activeSide()]->setFocus();
}

void TableCompareView::showDisplayFilterBar()
{
	ensureFilterBar();
	if (!displayFilter().isEmpty())
		m_filterBar->setFilterText(displayFilter());
	m_filterBar->focusField();
}

void TableCompareView::toggleDisplayFilterBar()
{
	if (m_filterBar == nullptr)
		ensureFilterBar();
	else
		hideFilterBar();
}

void TableCompareView::applyDisplayFilter()
{
	if (m_filterBar == nullptr)
		return;
	QGuiApplication::setOverrideCursor(Qt::WaitCursor);
	// the text as it is typed: saving it reads the list again, which puts
	// its latest entry in the field
	const QString text = m_filterBar->filterText();
	m_filterBar->saveFilterText();
	m_displayFilter->SetStringOrExpression(text.toStdString());
	if (!text.isEmpty()
		&& m_displayFilter->GetFilterExpression().errorCode == FILTER_ERROR_NO_ERROR)
		m_filterBar->setFilterApplied(true);
	// FlushAndRescan(true): the comparison runs again, and hides the rows
	const int side = activeSide();
	recompare();
	m_tables[side]->setFocus();
	QGuiApplication::restoreOverrideCursor();
}

void TableCompareView::setDisplayLineFilter(const QString &filter)
{
	m_displayFilter->SetStringOrExpression(filter.toStdString());
}

void TableCompareView::syncDisplayLineFilterUI()
{
	ensureFilterBar();
	const QString filter = displayFilter();
	m_filterBar->setFilterText(filter);
	// CBN_EDITCHANGE: the field checked and no longer applied
	m_filterBar->setFilterApplied(false);
	if (!filter.isEmpty()
		&& m_displayFilter->GetFilterExpression().errorCode == FILTER_ERROR_NO_ERROR)
		m_filterBar->setFilterApplied(true);
}

void TableCompareView::buildHeaderMenu(int side, int column, QMenu *menu)
{
	QAction *headers = menu->addAction(tr("Use First Line as Headers"));
	headers->setObjectName(QStringLiteral("useFirstLineAsHeaders"));
	headers->setCheckable(true);
	headers->setChecked(m_firstRowIsHeader);
	connect(headers, &QAction::triggered, m_actHeader, &QAction::setChecked);
	QAction *fit = menu->addAction(tr("Auto-Fit All Columns"));
	fit->setObjectName(QStringLiteral("autoFitAllColumns"));
	connect(fit, &QAction::triggered, this, &TableCompareView::autoFitColumns);
	menu->addSeparator();
	QMenu *ignore = menu->addMenu(tr("&Ignore This Column"));
	ignore->setObjectName(QStringLiteral("ignoreColumn"));
	// OnUpdateIgnoreColumnInComparison: plugins on and a column clicked, in
	// a table the engine can split (its delimiter and quote in ASCII)
	const bool canIgnore = GetOptionsMgr()->GetBool(OPT_PLUGINS_ENABLED) && column >= 0
		&& lm::engineTableProps(m_sides[side].props).istable;
	// GetKeyState(VK_CONTROL) as the command runs: the key held on the
	// click (Qt's Ctrl, the Command key on macOS) adds the column
	const auto adding = []() {
		return QGuiApplication::keyboardModifiers().testFlag(Qt::ControlModifier);
	};
	QAction *allPanes = ignore->addAction(tr("In &All Panes"));
	allPanes->setObjectName(QStringLiteral("ignoreColumnInAllPanes"));
	allPanes->setEnabled(canIgnore);
	connect(allPanes, &QAction::triggered, this, [this, column, adding]() {
		ignoreColumnInComparison(column, QString(), adding());
	});
	QAction *thisPane = ignore->addAction(tr("In &This Pane Only (Column Not in Other Files)"));
	thisPane->setObjectName(QStringLiteral("ignoreColumnInThisPane"));
	thisPane->setEnabled(canIgnore);
	connect(thisPane, &QAction::triggered, this, [this, side, column, adding]() {
		ignoreColumnInComparison(column, QString::number(side + 1), adding());
	});
#ifdef Q_OS_MACOS
	QAction *hint = ignore->addAction(tr("(\u2318+Click to add another column)"));
#else
	QAction *hint = ignore->addAction(tr("(Ctrl+Click to add another column)"));
#endif
	hint->setObjectName(QStringLiteral("ignoreColumnHint"));
	hint->setEnabled(false);
	ignore->addSeparator();
	QAction *reset = ignore->addAction(tr("&Reset All"));
	reset->setObjectName(QStringLiteral("ignoreColumnResetAll"));
	connect(reset, &QAction::triggered, this, &TableCompareView::resetIgnoredColumnsInComparison);
	// OnUpdateExcludeColumnFromAlignment: as the Ignore's
	QMenu *exclude = menu->addMenu(tr("E&xclude This Column from Alignment"));
	exclude->setObjectName(QStringLiteral("excludeColumnFromAlignment"));
	QAction *excludeAll = exclude->addAction(tr("In &All Panes"));
	excludeAll->setObjectName(QStringLiteral("excludeColumnInAllPanes"));
	excludeAll->setEnabled(canIgnore);
	connect(excludeAll, &QAction::triggered, this, [this, column, adding]() {
		excludeColumnFromAlignment(column, QString(), adding());
	});
	QAction *excludeThis = exclude->addAction(tr("In &This Pane Only (Column Not in Other Files)"));
	excludeThis->setObjectName(QStringLiteral("excludeColumnInThisPane"));
	excludeThis->setEnabled(canIgnore);
	connect(excludeThis, &QAction::triggered, this, [this, side, column, adding]() {
		excludeColumnFromAlignment(column, QString::number(side + 1), adding());
	});
	QAction *excludeHint = exclude->addAction(hint->text());
	excludeHint->setObjectName(QStringLiteral("excludeColumnHint"));
	excludeHint->setEnabled(false);
	exclude->addSeparator();
	QAction *excludeReset = exclude->addAction(tr("&Reset All"));
	excludeReset->setObjectName(QStringLiteral("excludeColumnResetAll"));
	connect(excludeReset, &QAction::triggered, this,
		&TableCompareView::resetExcludedColumnsFromAlignment);
	QMenu *filter = menu->addMenu(tr("&Filter by This Column"));
	const struct { const char *text; const char *name; } kinds[] = {
		{ QT_TR_NOOP("&Text..."), "filterColumnText" },
		{ QT_TR_NOOP("&Number..."), "filterColumnNumber" },
		{ QT_TR_NOOP("&Date/Time..."), "filterColumnDateTime" },
	};
	for (int kind = 0; kind < 3; ++kind)
	{
		QAction *action = filter->addAction(tr(kinds[kind].text));
		action->setObjectName(QLatin1String(kinds[kind].name));
		connect(action, &QAction::triggered, this,
			[this, side, column, kind]() { addColumnToDisplayFilter(side, column, kind); });
	}
}

void TableCompareView::addColumnToDisplayFilter(int side, int column, int dataType)
{
	if (column < 0 || dataType < 0 || dataType > 2)
		return; // (CMergeEditView::OnFilterMenuColumn: no column was clicked)
	// a menu that is asked without being shown: the side's own columns,
	// joined with AND
	LineFilterMenu menu(this);
	// upstream's sides: 1 left, 2 middle, 3 right
	menu.setTarget(side == m_paneCount - 1 ? 3 : side + 1, 0, column);
	const std::optional<QString> filter =
		menu.apply(LineFilterMenu::ColumnText + dataType, displayFilter());
	if (!filter.has_value())
		return;
	ensureFilterBar();
	m_displayFilter->SetStringOrExpression(filter->toStdString());
	m_filterBar->setFilterText(displayFilter());
	applyDisplayFilter();
}

namespace
{

/** MergeDoc.cpp's ToggleColumnExpressionInPipeline: a column left out by
    a ColumnRange("!N") line expression of a pipeline, for every file (an
    empty prefix) or for the files of the prefix ("2" the second); add
    keeps the columns left out before. False, logged, when the pipeline
    does not read. */
bool toggleColumnExpressionInPipeline(String &pipeline, int column, const String &panePrefix, bool add)
{
	String errorMessage;
	auto expressions = PluginForFile::ParsePluginPipeline(pipeline, errorMessage);
	if (!errorMessage.empty())
	{
		RootLogger::Error(errorMessage);
		return false;
	}

	uint8_t targetFlags = 0xff;
	if (!panePrefix.empty())
	{
		targetFlags = 0;
		for (const tchar_t ch : panePrefix)
		{
			if (ch >= '1' && ch <= '3')
				targetFlags |= 1 << (ch - '1');
		}
	}

	const String expressionPrefix = _T("ColumnRange(\"");
	const String columnNumber = strutils::format(_T("%d"), column + 1);
	const String columnSuffix = _T("\")");

	bool found = false;
	for (auto &pipelineItem : expressions)
	{
		auto *lineExpression = std::get_if<PluginForFile::FilterExpressionPipelineItem>(&pipelineItem);
		if (!lineExpression || lineExpression->targetFlags != targetFlags ||
			lineExpression->expression.compare(0, expressionPrefix.size(), expressionPrefix) != 0 ||
			lineExpression->expression.size() < expressionPrefix.size() + columnSuffix.size() ||
			lineExpression->expression.compare(lineExpression->expression.size() - columnSuffix.size(),
				columnSuffix.size(), columnSuffix) != 0)
			continue;
		// only the items this makes (their specification starts with '!')
		const size_t checkBegin = expressionPrefix.size();
		if (lineExpression->expression.size() <= checkBegin ||
			lineExpression->expression[checkBegin] != _T('!'))
			continue;
		found = true;
		const size_t specBegin = expressionPrefix.size();
		const size_t specLength = lineExpression->expression.size() - specBegin - columnSuffix.size();
		String specification = lineExpression->expression.substr(specBegin, specLength);
		if (add)
		{
			if (specification == _T("!"))
				specification += columnNumber;
			else if (specification != _T("!") + columnNumber)
			{
				specification += _T(",!");
				specification += columnNumber;
			}
		}
		else
			specification = _T("!") + columnNumber;
		lineExpression->expression = expressionPrefix + specification + columnSuffix;
		break;
	}
	if (!found)
	{
		expressions.push_back(PluginForFile::FilterExpressionPipelineItem{
			targetFlags, expressionPrefix + _T("!") + columnNumber + columnSuffix });
	}

	pipeline = PluginForFile::MakePluginPipeline(expressions);
	return true;
}

/** MergeDoc.cpp's RemoveColumnExpressionsFromPipeline: those expressions
    gone from a pipeline. */
bool removeColumnExpressionsFromPipeline(String &pipeline)
{
	String errorMessage;
	const auto expressions = PluginForFile::ParsePluginPipeline(pipeline, errorMessage);
	if (!errorMessage.empty())
	{
		RootLogger::Error(errorMessage);
		return false;
	}
	std::vector<PluginForFile::PipelineItem> updatedExpressions;
	for (const auto &pipelineItem : expressions)
	{
		const auto *lineExpression = std::get_if<PluginForFile::FilterExpressionPipelineItem>(&pipelineItem);
		const String ignorePrefix = _T("ColumnRange(\"!");
		if (lineExpression &&
			lineExpression->expression.compare(0, ignorePrefix.size(), ignorePrefix) == 0 &&
			lineExpression->expression.size() >= ignorePrefix.size() + 2 &&
			lineExpression->expression.compare(lineExpression->expression.size() - 2, 2, _T("\")")) == 0)
			continue;
		updatedExpressions.push_back(pipelineItem);
	}
	pipeline = PluginForFile::MakePluginPipeline(updatedExpressions);
	return true;
}

} // namespace

void TableCompareView::ignoreColumnInComparison(int column, const QString &panePrefix, bool add)
{
	String pipeline = m_prediffPipeline.toStdString();
	if (!toggleColumnExpressionInPipeline(pipeline, column, panePrefix.toStdString(), add))
		return;
	m_prediffPipeline = QString::fromStdString(pipeline);
	// FlushAndRescan(true)
	recompare();
}

void TableCompareView::resetIgnoredColumnsInComparison()
{
	String pipeline = m_prediffPipeline.toStdString();
	if (!removeColumnExpressionsFromPipeline(pipeline))
		return;
	m_prediffPipeline = QString::fromStdString(pipeline);
	recompare();
}

void TableCompareView::excludeColumnFromAlignment(int column, const QString &panePrefix, bool add)
{
	String pipeline = m_alignPipeline.toStdString();
	if (!toggleColumnExpressionInPipeline(pipeline, column, panePrefix.toStdString(), add))
		return;
	m_alignPipeline = QString::fromStdString(pipeline);
	recompare();
}

void TableCompareView::resetExcludedColumnsFromAlignment()
{
	String pipeline = m_alignPipeline.toStdString();
	if (!removeColumnExpressionsFromPipeline(pipeline))
		return;
	m_alignPipeline = QString::fromStdString(pipeline);
	recompare();
}

::TableProps TableCompareView::currentTableProperties(int side) const
{
	return lm::engineTableProps(m_sides[side].props);
}

void TableCompareView::autoFitColumns()
{
	// upstream measures every buffer's cells for one set of widths
	for (int side = 0; side < m_paneCount; ++side)
		m_tables[side]->resizeColumnsToContents();
	const int columns = m_models[0]->columnCount();
	for (int column = 0; column < columns; ++column)
	{
		int width = 0;
		for (int side = 0; side < m_paneCount; ++side)
			width = qMax(width, m_tables[side]->columnWidth(column));
		for (int side = 0; side < m_paneCount; ++side)
			m_tables[side]->setColumnWidth(column, width);
	}
}

/** Cells that differ between the paired rows of each difference: with
    three sides, a cell that differs from the same cell of any other side
    that has the row. */
void TableCompareView::computeCellDiffs()
{
	for (QSet<quint64> &cells : m_cellDiffs)
		cells.clear();
	for (const Block &block : m_blocks)
	{
		if (block.trivial)
			continue;
		int rows = 0;
		for (int side = 0; side < m_paneCount; ++side)
			rows = qMax(rows, block.end[side] - block.begin[side] + 1);
		for (int k = 0; k < rows; ++k)
		{
			// the sides that have the k-th row of the difference
			const QStringList *cells[3] = {};
			int real[3] = { -1, -1, -1 };
			for (int side = 0; side < m_paneCount; ++side)
			{
				const int row = block.begin[side] + k;
				if (row <= block.end[side] && row >= 0
					&& row < static_cast<int>(m_sides[side].cells.size()))
				{
					real[side] = row;
					cells[side] = &m_sides[side].cells[row];
				}
			}
			for (int a = 0; a < m_paneCount; ++a)
			{
				for (int b = a + 1; b < m_paneCount; ++b)
				{
					if (cells[a] == nullptr || cells[b] == nullptr)
						continue;
					const int columns = qMax(cells[a]->size(), cells[b]->size());
					for (int col = 0; col < columns; ++col)
					{
						if (cells[a]->value(col) == cells[b]->value(col))
							continue;
						m_cellDiffs[a].insert(cellKey(real[a], col));
						m_cellDiffs[b].insert(cellKey(real[b], col));
					}
				}
			}
		}
	}
}

QString TableCompareView::statusTextForTest() const
{
	return m_status->text();
}

void TableCompareView::updateStatus()
{
	QString text;
	// MergeTextFormatter::GetDiffStatusString: the ignored differences
	// apart, out of the numbers
	int ignored = 0;
	for (const Block &block : m_blocks)
		if (block.trivial)
			++ignored;
	int index = 0;
	if (m_current >= 0)
		for (int b = 0; b <= m_current
			&& b < static_cast<int>(m_blocks.size()); ++b)
			if (!m_blocks[b].trivial)
				++index;
	if (ignored > 0)
		text = index > 0
			? tr("Diff. %1 of %2 (%3 ign.)").arg(index).arg(m_diffCount).arg(ignored)
			: m_diffCount == 1 ? tr("1 Difference (%1 ign.)").arg(ignored)
			: tr("%1 Differences (%2 ign.)").arg(m_diffCount).arg(ignored);
	else if (m_diffCount == 0)
		text = tr("Files are identical");
	else if (index > 0)
		text = tr("Difference %1 of %2").arg(index).arg(m_diffCount);
	else
		text = tr("%n difference(s) found", nullptr, m_diffCount);
	// the cell F4 selected in the current difference
	if (index > 0 && m_curCell.index >= 0 && m_curCell.count > 0)
		text += tr(", Word Diff. %1 of %2").arg(m_curCell.index + 1).arg(m_curCell.count);
	// each side's delimiter when the Table options give them different ones
	const auto delimiterName = [this](int side) {
		const QChar delimiter = m_sides[side].props.delimiter;
		return delimiter == QLatin1Char('\t') ? tr("tab") : QString(delimiter);
	};
	bool sameDelimiter = true;
	for (int side = 1; side < m_paneCount; ++side)
		sameDelimiter = sameDelimiter
			&& m_sides[side].props.delimiter == m_sides[0].props.delimiter;
	QStringList delimiters{ delimiterName(0) };
	for (int side = 1; !sameDelimiter && side < m_paneCount; ++side)
		delimiters.append(delimiterName(side));
	text += tr("  \xE2\x80\xA2  delimiter: %1").arg(delimiters.join(QStringLiteral(" | ")));
	if (isModified())
		text += tr("  \xE2\x80\xA2 unsaved changes");
	m_status->setText(text);
	for (int side = 0; side < m_paneCount; ++side)
		updateHeader(side);
}

int TableCompareView::nextActive(int from, int direction) const
{
	// (not a difference the display filter hides whole: upstream's
	// Find...NonFilteredDiff)
	for (int b = from + direction;
		b >= 0 && b < static_cast<int>(m_blocks.size()); b += direction)
		if (!m_blocks[b].trivial && !blockFiltered(b))
			return b;
	return -1;
}

/** CMergeDoc::SetCurrentDiff: another current difference drops the cell F4
    selected, which the status bar tells. */
void TableCompareView::setCurrentDiff(int blockIndex)
{
	const int old = m_current;
	m_current = blockIndex;
	if (old != m_current)
	{
		m_curCell = CurrentCell();
		m_curCell.diff = m_current;
	}
}

void TableCompareView::gotoDiff(int blockIndex)
{
	if (blockIndex < 0 || blockIndex >= static_cast<int>(m_blocks.size()))
		return;
	setCurrentDiff(blockIndex);
	const int modelRow = modelRowOf(m_blocks[blockIndex].viewBegin);
	for (int side = 0; side < m_paneCount; ++side)
		m_models[side]->refresh(m_models[side]->columnCount());
	// the rows as tall as their cells again before the scroll is judged
	fitRowHeights();
	if (modelRow >= 0)
		scrollDiffIntoView(blockIndex);
	// upstream's SelectDiff puts the cursor at the start of the difference,
	// nothing selected
	for (int i = 0; i < m_paneCount && modelRow >= 0; ++i)
	{
		m_tables[i]->selectionModel()->clearSelection();
		m_tables[i]->selectionModel()->setCurrentIndex(
			m_models[i]->index(modelRow, 0), QItemSelectionModel::NoUpdate);
	}
	updateStatus();
}

/** CMergeEditView::ShowDiff's scroll, as in the file comparison (the table
    is WinMerge's text view in table mode): none while the difference
    shows whole with CONTEXT_LINES_BELOW rows to spare under it, otherwise
    its first row goes CONTEXT_LINES_ABOVE rows below the top (issue #10);
    then EnsureVisible brings its first column in. */
void TableCompareView::scrollDiffIntoView(int blockIndex)
{
	constexpr int contextLinesAbove = 5;
	constexpr int contextLinesBelow = 3;
	const Block &block = m_blocks[blockIndex];
	const QTableView *table = m_tables[activeSide()];
	// upstream counts lines on screen, a row whose cells have several
	// lines taking as many (its sublines): in pixels here, by the rows'
	// heights
	const int line = qMax(1, table->verticalHeader()->defaultSectionSize());
	const int screen = table->viewport()->height() / line * line;
	const int start = modelRowOf(block.viewBegin);
	const int end = modelRowOf(qMax(block.viewBegin, block.viewEnd));
	const int startY = table->rowViewportPosition(start);
	const int endY = table->rowViewportPosition(end) + table->rowHeight(end);
	// upstream's height, the last line's sublines plus one: a line more
	// than the difference has
	const int height = endY - startY + line;
	if (startY < 0 || endY > screen - contextLinesBelow * line || height >= screen)
	{
		// CONTEXT_LINES_ABOVE lines over its first one, when it has more
		int row = start;
		if (startY - table->rowViewportPosition(0) > contextLinesAbove * line)
			for (int above = 0; row > 0 && above < contextLinesAbove * line;)
				above += table->rowHeight(--row);
		for (int i = 0; i < m_paneCount; ++i)
			m_tables[i]->scrollTo(m_models[i]->index(row, 0),
				QAbstractItemView::PositionAtTop);
	}
	for (int i = 0; i < m_paneCount; ++i)
		m_tables[i]->scrollTo(m_models[i]->index(start, 0),
			QAbstractItemView::EnsureVisible);
}

int TableCompareView::activeSide() const
{
	for (int side = 0; side < m_paneCount; ++side)
		if (m_tables[side]->hasFocus())
			return side;
	return qMin(m_activeSide, m_paneCount - 1);
}

void TableCompareView::focusActivePane()
{
	m_tables[activeSide()]->setFocus();
}

void TableCompareView::setActiveSide(int side)
{
	m_activeSide = side;
	for (int i = 0; i < m_paneCount; ++i)
		m_headers[i]->setActive(i == side);
}

void TableCompareView::updateHeader(int side)
{
	// upstream's UpdateHeaderPath: the description or the path, given to
	// the bar only when it changes
	QString caption = m_descriptions[side].isEmpty() ? m_sides[side].path : m_descriptions[side];
	if (caption.isEmpty())
		caption = untitledName(side);
	const QString text = (m_sides[side].modified ? QStringLiteral("* ") : QString()) + caption;
	m_headers[side]->setPath(m_sides[side].path);
	m_headers[side]->setActive(side == m_activeSide);
	if (text == m_headerTexts[side])
		return;
	m_headerTexts[side] = text;
	m_headers[side]->setOriginalText(text);
}

/** Upstream's ChangeFile (the table being its text window): both files
    are opened again, the new one on its side with its description, then
    MoveOnLoad. */
bool TableCompareView::changeFile(int side, const QString &path, const QString &description)
{
	if (side < 0 || side >= m_paneCount || path.isEmpty())
		return false;
	// PromptAndSaveIfNeeded
	if (m_savePrompt && !m_savePrompt())
		return false;
	QStringList files = paths();
	files[side] = path;
	// refuse before touching anything, as reload does
	for (const QString &file : files)
	{
		QFile probe(file);
		if (!file.isEmpty() && !probe.open(QIODevice::ReadOnly))
		{
			lm::showError(this, tr("cannot open %1").arg(file));
			return false;
		}
	}
	const bool wasModified = isModified();
	QString error;
	if (!compare(files, &error))
	{
		lm::showError(this, error);
		return false;
	}
	m_descriptions[side] = description;
	updateHeader(side);
	m_actSave->setEnabled(isModified());
	if (wasModified != isModified())
		emit modifiedChanged(isModified());

	// MoveOnLoad: the first difference when the option asks, the first
	// row otherwise
	if (OptionsDialog::scrollToFirstDiff() && m_diffCount > 0)
	{
		gotoFirstDiff();
	}
	else if (m_models[m_activeSide]->rowCount() > 0)
	{
		const QModelIndex first = m_models[m_activeSide]->index(0, 0);
		m_tables[m_activeSide]->setCurrentIndex(first);
		m_tables[m_activeSide]->scrollTo(first);
	}

	// OpenDocs tells when the files are identical
	emit rescanned();
	emit pathsChanged();
	return true;
}

QString TableCompareView::untitledName(int side) const
{
	if (side == 0)
		return tr("Untitled Left");
	if (side == 1 && m_paneCount == 3)
		return tr("Untitled Middle");
	return tr("Untitled Right");
}

void TableCompareView::editActivePanePath()
{
	m_headers[m_activeSide]->editPath();
}

/** Upstream's Next/PrevSignificantDiffFromLine, past the differences
    nextActive skips: the first to stop at that starts at the view row or
    after it (direction +1), or ends at it or before it (-1). */
int TableCompareView::nextActiveFromRow(int viewRow, int direction) const
{
	const int count = static_cast<int>(m_blocks.size());
	for (int b = direction > 0 ? 0 : count - 1; b >= 0 && b < count; b += direction)
	{
		const Block &block = m_blocks[b];
		if (block.trivial || blockFiltered(b))
			continue;
		if (direction > 0 ? block.viewBegin >= viewRow : block.viewEnd <= viewRow)
			return b;
	}
	return -1;
}

/** Upstream's LineToDiff for a significant difference: the one the view
    row is in, -1 when it is in none. */
int TableCompareView::diffAtRow(int viewRow) const
{
	for (int b = 0; b < static_cast<int>(m_blocks.size()); ++b)
		if (!m_blocks[b].trivial && viewRow >= m_blocks[b].viewBegin
			&& viewRow <= m_blocks[b].viewEnd)
			return b;
	return -1;
}

/** The view row of the active grid's current cell (the first row before
    there is one), moved by the offset; the first row on screen when that
    is no row (upstream's IsValidTextPosY and m_nTopLine). */
int TableCompareView::searchRow(int offset) const
{
	const QTableView *table = m_tables[activeSide()];
	const QModelIndex index = table->currentIndex();
	const int viewRow = (index.isValid() ? m_modelRows.value(index.row(), 0) : 0) + offset;
	if (viewRow < 0 || viewRow >= m_viewToReal[0].size())
		return m_modelRows.value(qMax(0, table->rowAt(0)), 0);
	return viewRow;
}

/** Upstream's IsDiffVisible on the active grid: the shown rows of the
    difference all on screen, and fewer than the screen holds. */
bool TableCompareView::diffOnScreen(int blockIndex) const
{
	const Block &block = m_blocks[blockIndex];
	const auto first = std::lower_bound(m_modelRows.cbegin(), m_modelRows.cend(), block.viewBegin);
	const auto last = std::upper_bound(m_modelRows.cbegin(), m_modelRows.cend(), block.viewEnd);
	if (first >= last)
		return false;
	const QTableView *table = m_tables[activeSide()];
	const int lastRow = static_cast<int>(last - m_modelRows.cbegin()) - 1;
	const int top = table->rowViewportPosition(static_cast<int>(first - m_modelRows.cbegin()));
	const int bottom = table->rowViewportPosition(lastRow) + table->rowHeight(lastRow);
	const int screen = table->viewport()->height();
	return top >= 0 && bottom <= screen && bottom - top < screen;
}

/** Upstream's DeselectDiffIfCursorNotInCurrentDiff, on a click: a cell
    outside the current difference leaves none current. */
void TableCompareView::deselectDiffIfCursorNotInCurrentDiff(int modelRow)
{
	if (m_current < 0 || m_current >= static_cast<int>(m_blocks.size()))
		return;
	const int viewRow = m_modelRows.value(modelRow, -1);
	if (viewRow >= m_blocks[m_current].viewBegin && viewRow <= m_blocks[m_current].viewEnd)
		return;
	setCurrentDiff(-1);
	for (int side = 0; side < m_paneCount; ++side)
		m_models[side]->recolor();
	updateStatus();
}

/** Upstream's OnNextdiff (FindNextNonFilteredDiff): the difference after
    the current one while that one is on screen; otherwise the next from
    the cursor, past the first row of the difference it may be in. */
void TableCompareView::gotoNextDiff()
{
	int next = -1;
	if (m_current >= 0 && diffOnScreen(m_current))
		next = nextActive(m_current, +1);
	else
		next = nextActiveFromRow(searchRow(m_current >= 0 ? 1 : 0), +1);
	if (next >= 0)
		gotoDiff(next);
}

/** Upstream's OnPrevdiff, the same way back. */
void TableCompareView::gotoPrevDiff()
{
	int prev = -1;
	if (m_current >= 0 && diffOnScreen(m_current))
		prev = nextActive(m_current, -1);
	else
		prev = nextActiveFromRow(searchRow(m_current >= 0 ? -1 : 0), -1);
	if (prev >= 0)
		gotoDiff(prev);
}

void TableCompareView::gotoFirstDiff()
{
	const int first = nextActive(-1, +1);
	if (first >= 0)
		gotoDiff(first);
}

void TableCompareView::gotoLastDiff()
{
	const int last = nextActive(static_cast<int>(m_blocks.size()), -1);
	if (last >= 0)
		gotoDiff(last);
}

/** Make the difference under the given model row current (the table
 *  version of WinMerge's LineToDiff + SelectDiff). */
void TableCompareView::selectDiffAtModelRow(int modelRow)
{
	const int viewRow = m_modelRows.value(modelRow, -1);
	for (int b = 0; b < static_cast<int>(m_blocks.size()); ++b)
		if (!m_blocks[b].trivial && viewRow >= m_blocks[b].viewBegin
			&& viewRow <= m_blocks[b].viewEnd)
		{
			gotoDiff(b);
			return;
		}
}

void TableCompareView::selectDiffAtCursor()
{
	const QModelIndex index = m_tables[activeSide()]->currentIndex();
	if (index.isValid())
		selectDiffAtModelRow(index.row());
}

TableCompareView::UndoEntry TableCompareView::captureEntry(int side,
	int viewBegin) const
{
	UndoEntry entry { side, m_sides[side].rawLines, m_sides[side].modified,
		m_saveSerial[side], viewBegin };
	entry.eols = m_sides[side].rowEols;
	return entry;
}

/** Swap the given side's live content with the snapshot (WinMerge's
 *  OnEditUndo re-selects the restored difference "so we may just merge
 *  it again"). */
void TableCompareView::applyEntry(const UndoEntry &entry)
{
	Side &side = m_sides[entry.side];
	side.rawLines = entry.lines;
	side.rowEols = entry.eols;
	side.cells.clear();
	for (const QString &line : side.rawLines)
		side.cells.push_back(splitRow(line, side.props));
	// once the side has been saved again the snapshot no longer matches
	// the file on disk, so the side stays marked as modified
	setSideModified(entry.side,
		entry.saveSerial == m_saveSerial[entry.side] ? entry.modified : true);

	QString error;
	runDiff(&error);
	rebuildModel();
	setCurrentDiff(-1);
	// an edit goes back to its cell, as upstream's undo of typing does
	if (entry.column >= 0)
	{
		updateStatus();
		showCell(entry.side, entry.realRow, entry.column);
		return;
	}
	for (int b = 0; b < static_cast<int>(m_blocks.size()); ++b)
		if (!m_blocks[b].trivial && m_blocks[b].viewEnd >= entry.viewBegin)
		{
			gotoDiff(b);
			return;
		}
	updateStatus();
}

void TableCompareView::pushUndo(const UndoEntry &entry)
{
	m_undoStack.append(entry);
	while (m_undoStack.size() > 200)
		m_undoStack.removeFirst();
	m_redoStack.clear();
	updateUndoActions();
}

void TableCompareView::undo()
{
	if (m_undoStack.isEmpty())
		return;
	const UndoEntry entry = m_undoStack.takeLast();
	UndoEntry current = captureEntry(entry.side, entry.viewBegin);
	current.realRow = entry.realRow;
	current.column = entry.column;
	m_redoStack.append(current);
	applyEntry(entry);
	// OnEditUndo: with nothing left to undo, Auto Merge again
	if (m_undoStack.isEmpty())
		m_autoMerged = false;
	updateUndoActions();
	// OnEditUndo's FlushAndRescan tells when the files are now identical
	emit rescanned();
}

void TableCompareView::redo()
{
	if (m_redoStack.isEmpty())
		return;
	const UndoEntry entry = m_redoStack.takeLast();
	UndoEntry current = captureEntry(entry.side, entry.viewBegin);
	current.realRow = entry.realRow;
	current.column = entry.column;
	m_undoStack.append(current);
	applyEntry(entry);
	updateUndoActions();
	emit rescanned();
}

void TableCompareView::clearHistory()
{
	m_undoStack.clear();
	m_redoStack.clear();
	// nothing to undo, nothing auto-merged; LibreMerge: the tables loaded
	// again too, where upstream's flag outlives a reload (OnFileReload)
	m_autoMerged = false;
	updateUndoActions();
}

void TableCompareView::updateUndoActions()
{
	m_actUndo->setEnabled(!m_undoStack.isEmpty());
	m_actRedo->setEnabled(!m_redoStack.isEmpty());
	updateAutoMergeAction();
}

void TableCompareView::swapSides()
{
	// snapshots refer to sides by index, which a swap would scramble; the
	// first side and the last trade places, as in the file comparison
	clearHistory();
	const int last = m_paneCount - 1;
	std::swap(m_sides[0], m_sides[last]);
	std::swap(m_descriptions[0], m_descriptions[last]);
	std::swap(m_saveSerial[0], m_saveSerial[last]);
	QString error;
	runDiff(&error);
	rebuildModel();
	setCurrentDiff(-1);
	updateStatus();
	emit pathsChanged();
}

void TableCompareView::focusNextPane()
{
	m_tables[(activeSide() + 1) % m_paneCount]->setFocus();
}

void TableCompareView::editCell(int side, int modelRow, int column, const QString &text,
	int join)
{
	if (side < 0 || side >= m_paneCount || column < 0)
		return;
	const int viewRow = m_modelRows.value(modelRow, -1);
	if (viewRow < 0)
		return;
	Side &s = m_sides[side];
	const int real = m_viewToReal[side].value(viewRow, -1);
	// upstream's table is its text: what is typed goes into the line as it
	// is, a delimiter outside quotes parting the cell, a line break outside
	// them the row; Backspace at a cell's start and Delete at its end take
	// the delimiter or the line break there, joining (worked on with "\n"
	// for every line break, the file's own written back)
	const QString value = displayText(text);
	int first = real;      // the first row the edit rewrites
	int count = 1;         // how many rows it rewrites
	int focusColumn = column;
	QString edited;
	if (real >= 0 && real < s.rawLines.size())
	{
		edited = withCell(displayText(s.rawLines.at(real)), s.props, column, value);
		const auto [start, end] = rawCellSpan(edited, s.props, column);
		if (join < 0 && column > 0 && start > 0)
		{
			edited.remove(start - 1, 1);
			focusColumn = column - 1;
		}
		else if (join < 0 && column == 0 && real > 0)
		{
			const QString previous = displayText(s.rawLines.at(real - 1));
			focusColumn = rawCellCount(previous, s.props) - 1;
			edited.prepend(previous);
			first = real - 1;
			count = 2;
		}
		else if (join > 0 && end >= 0 && end < edited.size())
			edited.remove(end, 1);
		else if (join > 0 && real + 1 < s.rawLines.size())
		{
			edited.append(displayText(s.rawLines.at(real + 1)));
			count = 2;
		}
	}
	else
	{
		// typing on a filler row makes it a row of the side's file, before
		// the side's rows that come after it
		if (value.isEmpty())
			return;
		first = 0;
		for (int v = 0; v < viewRow; ++v)
			if (m_viewToReal[side].value(v, -1) >= 0)
				++first;
		count = 0;
		edited = withCell(QString(), s.props, column, value);
	}
	QStringList records = splitRecords(edited, s.props);
	for (QString &record : records)
		record.replace(QLatin1Char('\n'), s.eol); // a quote's line breaks
	if (count == 1 && records.size() == 1 && records.first() == s.rawLines.at(first))
		return;

	UndoEntry entry = captureEntry(side, viewRow);
	entry.realRow = first;
	entry.column = focusColumn;
	pushUndo(entry);
	// the rows written keep the ending the last one replaced had, the ones
	// made between take the file's
	const QString lastEol = count > 0 ? s.rowEols.value(first + count - 1, s.eol) : s.eol;
	for (int i = 0; i < count; ++i)
	{
		s.rawLines.removeAt(first);
		s.rowEols.removeAt(first);
		s.cells.erase(s.cells.begin() + first);
	}
	for (int i = 0; i < records.size(); ++i)
	{
		s.rawLines.insert(first + i, records.at(i));
		s.rowEols.insert(first + i, i == records.size() - 1 ? lastEol : s.eol);
		s.cells.insert(s.cells.begin() + first + i, splitRow(records.at(i), s.props));
	}
	setSideModified(side, true);
	// FlushAndRescan: the tables are compared again with the edit
	QString error;
	runDiff(&error);
	rebuildModel();
	setCurrentDiff(-1);
	updateStatus();
	showCell(side, first, qMax(0, focusColumn));
}

void TableCompareView::showCell(int side, int realRow, int column)
{
	if (side < 0 || side >= m_paneCount)
		return;
	// the first shown row that is the side's row or comes after it
	int modelRow = -1;
	for (int row = 0; row < m_modelRows.size() && modelRow < 0; ++row)
		if (m_viewToReal[side].value(m_modelRows.at(row), -1) >= realRow)
			modelRow = row;
	if (modelRow < 0)
		modelRow = static_cast<int>(m_modelRows.size()) - 1;
	if (modelRow < 0)
		return;
	const QModelIndex index = m_models[side]->index(modelRow, qMax(0, column));
	m_tables[side]->setCurrentIndex(index);
	m_tables[side]->scrollTo(index);
}

bool TableCompareView::copySelectedCells(int sourceSide, int targetSide)
{
	// upstream's copy of the selected word differences, which a column
	// selection makes the selected cells' in its table; one selected cell
	// is the cursor, as a click puts it there, and the difference goes whole
	const QItemSelectionModel *selection = m_tables[activeSide()]->selectionModel();
	const QModelIndexList selected = selection->selectedIndexes();
	if (!hasCellSelection(activeSide()))
		return false;
	const Side &from = m_sides[sourceSide];
	Side &to = m_sides[targetSide];

	// whole rows (their headers clicked): the differences they are in go
	// whole, as upstream copies the differences a selection of lines takes
	// in (CopyMultipleList), each from the bottom up so the rows above keep
	// their places
	bool wholeRows = true;
	for (const QModelIndex &index : selected)
		wholeRows = wholeRows && selection->isRowSelected(index.row(), QModelIndex());
	if (wholeRows)
	{
		std::set<int> blocks;
		for (const QModelIndex &index : selected)
		{
			const int block = diffAtRow(m_modelRows.value(index.row(), -1));
			if (block >= 0)
				blocks.insert(block);
		}
		if (blocks.empty())
			return true;
		pushUndo(captureEntry(targetSide, m_blocks[*blocks.begin()].viewBegin));
		for (auto it = blocks.rbegin(); it != blocks.rend(); ++it)
		{
			const Block &block = m_blocks[*it];
			// the rows take their line endings along
			QStringList rows;
			QStringList eols;
			for (int row = block.begin[sourceSide];
				row <= block.end[sourceSide] && row < from.rawLines.size(); ++row)
			{
				rows.append(from.rawLines.at(qMax(0, row)));
				eols.append(rowEol(sourceSide, qMax(0, row)));
			}
			const int first = block.begin[targetSide];
			const int count = qMax(0, block.end[targetSide] - block.begin[targetSide] + 1);
			for (int k = 0; k < count; ++k)
			{
				to.rawLines.removeAt(first);
				to.rowEols.removeAt(first);
			}
			for (int k = 0; k < rows.size(); ++k)
			{
				to.rawLines.insert(first + k, rows.at(k));
				to.rowEols.insert(first + k, eols.at(k));
			}
		}
		to.cells.clear();
		for (const QString &line : to.rawLines)
			to.cells.push_back(splitRow(line, to.props));
		setSideModified(targetSide, true);
		QString error;
		runDiff(&error);
		rebuildModel();
		setCurrentDiff(-1);
		updateStatus();
		// FlushAndRescan tells when the files are now identical
		emit rescanned();
		return true;
	}

	bool copied = false;
	for (const QModelIndex &index : selected)
	{
		const int viewRow = m_modelRows.value(index.row(), -1);
		if (viewRow < 0 || diffAtRow(viewRow) < 0)
			continue; // a cell of no difference to copy
		const int fromReal = m_viewToReal[sourceSide].value(viewRow, -1);
		const int toReal = m_viewToReal[targetSide].value(viewRow, -1);
		if (fromReal < 0 || toReal < 0)
			continue; // a row one side lacks goes with the whole difference
		const int column = index.column();
		const QString value = from.cells[fromReal].value(column);
		if (value == to.cells[toReal].value(column))
			continue;
		if (!copied)
		{
			pushUndo(captureEntry(targetSide, viewRow));
			copied = true;
		}
		const QString &fromLine = from.rawLines.at(fromReal);
		const auto [start, end] = rawCellSpan(fromLine, from.props, column);
		const bool quoted = start >= 0 && start < end && !from.props.quote.isNull()
			&& fromLine.at(start) == from.props.quote;
		to.rawLines[toReal] = withCell(to.rawLines.at(toReal), to.props, column,
			rawValue(value, to.props, quoted));
		to.cells[toReal] = splitRow(to.rawLines.at(toReal), to.props);
	}
	if (copied)
	{
		setSideModified(targetSide, true);
		QString error;
		runDiff(&error);
		rebuildModel();
		setCurrentDiff(-1);
		updateStatus();
		emit rescanned();
	}
	return true;
}

void TableCompareView::copyToRight()
{
	const int target = qMin(activeSide() + 1, m_paneCount - 1);
	copyCurrentDiff(target - 1, target);
}

void TableCompareView::copyToLeft()
{
	const int target = qMax(activeSide() - 1, 0);
	copyCurrentDiff(target + 1, target);
}

void TableCompareView::copyFromLeft()
{
	// (MenuIDtoXY: none from the first grid)
	const int active = activeSide();
	if (active > 0)
		copyCurrentDiff(active - 1, active);
}

void TableCompareView::copyFromRight()
{
	const int active = activeSide();
	if (active < m_paneCount - 1)
		copyCurrentDiff(active + 1, active);
}

bool TableCompareView::selectedViewRows(int side, int *first, int *last) const
{
	const QModelIndexList selected = m_tables[side]->selectionModel()->selectedIndexes();
	if (selected.isEmpty())
		return false;
	*first = INT_MAX;
	*last = -1;
	for (const QModelIndex &index : selected)
	{
		const int viewRow = m_modelRows.value(index.row(), -1);
		*first = qMin(*first, viewRow);
		*last = qMax(*last, viewRow);
	}
	return *last >= 0;
}

bool TableCompareView::hasCellSelection(int side) const
{
	const qsizetype selected = m_tables[side]->selectionModel()->selectedIndexes().size();
	return selected > 1 || (selected == 1 && atCurrentCell(side));
}

bool TableCompareView::selectedDiffs(int side, int *firstDiff, int *lastDiff) const
{
	int firstRow = -1;
	int lastRow = -1;
	if (!selectedViewRows(side, &firstRow, &lastRow))
		return false;
	*firstDiff = lineToDiff(firstRow);
	if (*firstDiff == -1)
		*firstDiff = nextActiveFromRow(firstRow, +1);
	*lastDiff = lineToDiff(lastRow);
	if (*lastDiff == -1)
		*lastDiff = nextActiveFromRow(lastRow, -1);
	return *firstDiff != -1 && *lastDiff >= *firstDiff;
}

int TableCompareView::lineToDiff(int viewRow) const
{
	for (int b = 0; b < static_cast<int>(m_blocks.size()); ++b)
		if (viewRow >= m_blocks[b].viewBegin && viewRow <= m_blocks[b].viewEnd)
			return b;
	return -1;
}

void TableCompareView::replaceRows(int blockIndex, int first, int last, int sourceSide,
	int targetSide)
{
	const Block &block = m_blocks[blockIndex];
	QStringList rows;
	QStringList eols;
	for (int viewRow = first; viewRow <= last; ++viewRow)
	{
		const int real = m_viewToReal[sourceSide].value(viewRow, -1);
		if (real >= 0)
		{
			rows.append(m_sides[sourceSide].rawLines.at(real));
			eols.append(rowEol(sourceSide, real));
		}
	}
	int at = -1;
	int count = 0;
	for (int viewRow = first; viewRow <= last; ++viewRow)
	{
		const int real = m_viewToReal[targetSide].value(viewRow, -1);
		if (real >= 0)
		{
			if (at < 0)
				at = real;
			++count;
		}
	}
	// none there: past the side's rows of the block before those view rows
	if (at < 0)
		at = block.begin[targetSide]
			+ qBound(0, first - block.viewBegin, qMax(0, block.end[targetSide] - block.begin[targetSide] + 1));
	QStringList &lines = m_sides[targetSide].rawLines;
	QStringList &ownEols = m_sides[targetSide].rowEols;
	for (int k = 0; k < count; ++k)
	{
		lines.removeAt(at);
		ownEols.removeAt(at);
	}
	for (int k = 0; k < rows.size(); ++k)
	{
		lines.insert(at + k, rows.at(k));
		ownEols.insert(at + k, eols.at(k));
	}
}

/** OnX2Y with selectedLineOnly: by the selection's rows when more than a
    cell is selected, GetSelectedDiffs's differences bottom up
    (CopyMultiplePartialList), or the current cell's row of the current
    difference (LineListCopy). */
void TableCompareView::copyLines(int sourceSide, int targetSide)
{
	if (sourceSide < 0 || sourceSide >= m_paneCount || targetSide < 0
		|| targetSide >= m_paneCount || sourceSide == targetSide)
		return;
	const int active = activeSide();
	int firstRow = -1;
	int lastRow = -1;
	int firstDiff = -1;
	int lastDiff = -1;
	if (hasCellSelection(active))
	{
		if (!selectedDiffs(active, &firstDiff, &lastDiff))
			return;
		selectedViewRows(active, &firstRow, &lastRow);
		if (hasInvisibleLines(firstDiff, lastDiff))
		{
			lm::showError(this, tr("Merging/copying differences that contain hidden lines is "
				"not currently supported.\n\nPlease clear the display filter or adjust the "
				"filter settings to show all lines before merging."));
			return;
		}
	}
	else
	{
		const QModelIndex index = m_tables[active]->currentIndex();
		if (!index.isValid())
			return;
		firstRow = lastRow = m_modelRows.value(index.row(), -1);
		firstDiff = m_current >= 0 ? m_current : diffAtRow(firstRow);
		lastDiff = firstDiff;
		if (firstDiff < 0 || m_blocks[firstDiff].trivial)
			return;
	}
	// (the first and the last by the rows the selection takes of them, as
	// LineListCopy; another row than the current difference's takes none)
	const auto rowsOf = [&](const Block &block) {
		return QPair<int, int>(qMax(firstRow, block.viewBegin), qMin(lastRow, block.viewEnd));
	};
	bool any = false;
	for (int b = firstDiff; b <= lastDiff; ++b)
		any = any || rowsOf(m_blocks[b]).first <= rowsOf(m_blocks[b]).second;
	if (!any)
		return;
	pushUndo(captureEntry(targetSide, qMax(firstRow, m_blocks[firstDiff].viewBegin)));
	for (int b = lastDiff; b >= firstDiff; --b)
	{
		const Block &block = m_blocks[b];
		if (block.trivial && b != lastDiff)
			continue;
		const auto [first, last] = rowsOf(block);
		if (first <= last)
			replaceRows(b, first, last, sourceSide, targetSide);
	}
	Side &to = m_sides[targetSide];
	to.cells.clear();
	for (const QString &line : to.rawLines)
		to.cells.push_back(splitRow(line, to.props));
	setSideModified(targetSide, true);
	QString error;
	runDiff(&error);
	rebuildModel();
	setCurrentDiff(-1);
	updateStatus();
	// FlushAndRescan tells when the files are now identical
	emit rescanned();
}

void TableCompareView::copySelectedDiffToClipboard(int side)
{
	if (side < 0 || side >= m_paneCount)
		return;
	const QModelIndex index = m_tables[activeSide()]->currentIndex();
	const int diff = m_current >= 0 ? m_current
		: index.isValid() ? diffAtRow(m_modelRows.value(index.row(), -1)) : -1;
	if (diff < 0 || diff >= static_cast<int>(m_blocks.size()))
		return;
	const Block &block = m_blocks[diff];
	const Side &s = m_sides[side];
	QString text;
	for (int row = qMax(0, block.begin[side]);
		row <= block.end[side] && row < s.rawLines.size(); ++row)
	{
		text += s.rawLines.at(row);
		if (row + 1 < s.rawLines.size() || s.hadFinalEol)
			text += rowEol(side, row);
	}
	if (!text.isEmpty())
		QGuiApplication::clipboard()->setText(text);
}

bool TableCompareView::atCurrentCell(int side) const
{
	if (m_curCell.side != side)
		return false;
	const QModelIndex index = m_tables[side]->currentIndex();
	if (!index.isValid() || index.column() != m_curCell.column
		|| m_modelRows.value(index.row(), -1) != m_curCell.viewRow)
		return false;
	// a row some side lacks goes with the whole difference
	for (int s = 0; s < m_paneCount; ++s)
		if (m_viewToReal[s].value(m_curCell.viewRow, -1) < 0)
			return false;
	return true;
}

QList<QPair<int, int>> TableCompareView::diffCells(int blockIndex) const
{
	const Block &block = m_blocks[blockIndex];
	QList<QPair<int, int>> cells;
	for (int viewRow = block.viewBegin; viewRow <= block.viewEnd; ++viewRow)
	{
		// only what a grid shows: not the header's row, nor a hidden one
		if (!std::binary_search(m_modelRows.cbegin(), m_modelRows.cend(), viewRow))
			continue;
		int columns = 0;
		bool lacking = false;
		for (int side = 0; side < m_paneCount; ++side)
		{
			const int real = m_viewToReal[side].value(viewRow, -1);
			if (real < 0)
				lacking = true;
			else if (real < static_cast<int>(m_sides[side].cells.size()))
				columns = qMax(columns, static_cast<int>(m_sides[side].cells[real].size()));
		}
		bool found = false;
		for (int column = 0; column < columns; ++column)
			for (int side = 0; side < m_paneCount; ++side)
			{
				const int real = m_viewToReal[side].value(viewRow, -1);
				if (real >= 0 && m_cellDiffs[side].contains(cellKey(real, column)))
				{
					cells.append({ viewRow, column });
					found = true;
					break;
				}
			}
		if (!found && lacking && !block.trivial)
			cells.append({ viewRow, 0 });
	}
	return cells;
}

/** CMergeDoc::Computelinediff, a cell being a difference inside the lines
    here: the one at the current cell on its row or after it, or from the
    one selected the next; past a block's last, the next block's first (the
    other way, the previous' last), round the file; a block without any,
    its first row. */
TableCompareView::CurrentCell TableCompareView::computeLineDiff(int side, bool reversed) const
{
	CurrentCell result;
	const int blockCount = static_cast<int>(m_blocks.size());
	if (blockCount == 0)
		return result;
	// DiffList's Next/PrevSignificantDiff(FromLine), First/LastSignificantDiff
	const auto nextFrom = [this, blockCount](int from, int direction) {
		for (int b = from + direction; b >= 0 && b < blockCount; b += direction)
			if (!m_blocks[b].trivial)
				return b;
		return -1;
	};
	const auto fromRow = [this, blockCount](int row, bool back) {
		for (int b = back ? blockCount - 1 : 0; b >= 0 && b < blockCount; b += back ? -1 : 1)
			if (!m_blocks[b].trivial
				&& (back ? m_blocks[b].viewEnd <= row : m_blocks[b].viewBegin >= row))
				return b;
		return -1;
	};
	const QModelIndex index = m_tables[side]->currentIndex();
	int y = m_modelRows.value(index.isValid() ? index.row() : 0, 0);
	const int x = index.isValid() ? index.column() : 0;
	int nCell = 0;
	QList<QPair<int, int>> cells;
	int nDiff = lineToDiff(y);
	// (an ignored difference is not gone through)
	if (nDiff != -1 && m_blocks[nDiff].trivial)
		nDiff = -1;
	if (nDiff != -1)
		cells = diffCells(nDiff);
	if (!cells.isEmpty())
	{
		const int size = static_cast<int>(cells.size());
		bool goToNext = true;
		if (m_curCell.side == side && m_curCell.viewRow == y && m_curCell.column == x)
		{
			nCell = m_curCell.index;
		}
		else
		{
			nCell = reversed ? size - 1 : 0;
			for (; nCell >= 0 && nCell < size; nCell += reversed ? -1 : 1)
			{
				if (cells[nCell].first != y)
					continue;
				if (reversed ? x >= cells[nCell].second : x <= cells[nCell].second)
				{
					goToNext = false;
					break;
				}
			}
		}
		if (goToNext)
		{
			if (!reversed)
			{
				if (nCell < size)
					++nCell;
				if (nCell == size)
				{
					y = m_blocks[nDiff].viewEnd;
					cells.clear();
				}
			}
			else if (nCell <= 0)
			{
				y = m_blocks[nDiff].viewBegin;
				cells.clear();
			}
			else
			{
				--nCell;
			}
		}
	}
	// round the file by the differences that count, none when none does
	if (cells.isEmpty())
	{
		nDiff = lineToDiff(y);
		nDiff = nDiff == -1 || m_blocks[nDiff].trivial ? fromRow(y, reversed)
			: nextFrom(nDiff, reversed ? -1 : 1);
		if (nDiff == -1)
			nDiff = nextFrom(reversed ? blockCount : -1, reversed ? -1 : 1);
		if (nDiff == -1)
			return result;
		cells = diffCells(nDiff);
		nCell = reversed ? static_cast<int>(cells.size()) - 1 : 0;
	}
	result.side = side;
	result.diff = nDiff;
	result.count = static_cast<int>(cells.size());
	if (cells.isEmpty())
	{
		result.viewRow = m_blocks[nDiff].viewBegin;
		result.column = 0;
		result.index = -1;
	}
	else
	{
		result.viewRow = cells[nCell].first;
		result.column = cells[nCell].second;
		result.index = nCell;
	}
	return result;
}

/** HighlightDiffRect in every grid, the one it started from setting the
    scroll of the others. */
void TableCompareView::selectCell(const CurrentCell &cell)
{
	const int modelRow = modelRowOf(cell.viewRow);
	if (modelRow < 0)
		return;
	const int active = cell.side;
	m_syncing = true;
	for (int side = 0; side < m_paneCount; ++side)
		if (side != active)
			m_tables[side]->setCurrentIndex(m_models[side]->index(modelRow, cell.column));
	m_tables[active]->setCurrentIndex(m_models[active]->index(modelRow, cell.column));
	const int top = m_tables[active]->verticalScrollBar()->value();
	const int left = m_tables[active]->horizontalScrollBar()->value();
	for (int side = 0; side < m_paneCount; ++side)
	{
		m_tables[side]->verticalScrollBar()->setValue(top);
		m_tables[side]->horizontalScrollBar()->setValue(left);
	}
	m_syncing = false;
}

void TableCompareView::selectLineDiff(bool reversed)
{
	const CurrentCell found = computeLineDiff(activeSide(), reversed);
	if (found.diff == -1)
	{
		m_curCell = found;
		updateStatus();
		lm::showInformation(this, tr("No differences found to select"));
		return;
	}
	// the difference F4 went into becomes the current one (SelectDiff),
	// and the cell is selected over the cursor that put at its start
	if (found.diff != m_current)
		gotoDiff(found.diff);
	m_curCell = found;
	selectCell(found);
	updateStatus();
}

QString TableCompareView::cellText(int side, int viewRow, int column) const
{
	const int real = m_viewToReal[side].value(viewRow, -1);
	return real >= 0 && real < static_cast<int>(m_sides[side].cells.size())
		? m_sides[side].cells[real].value(column) : QString();
}

void TableCompareView::addCellToDisplayFilter(int side)
{
	if (side < 0 || side >= m_paneCount)
		return;
	const QModelIndex index = m_tables[side]->currentIndex();
	if (!index.isValid())
		return;
	const QString text = cellText(side, m_modelRows.value(index.row(), -1), index.column());
	if (text.isEmpty())
		return;
	m_displayFilter->AddToExpression(
		_T("Line contains ") + LineFilterHelper::Quote(text.toStdString()), _T("AND"));
	ensureFilterBar();
	m_filterBar->setFilterText(displayFilter());
	applyDisplayFilter();
}

/** LibreMerge: line filters are switched on, as the substitution filters
    are below; upstream adds the filter with them off, the default, and
    nothing changes on screen. */
void TableCompareView::addSelectionToLineFilters(int side)
{
	if (side < 0 || side >= m_paneCount)
		return;
	QModelIndexList selected = m_tables[side]->selectionModel()->selectedIndexes();
	if (selected.isEmpty())
		return;
	std::sort(selected.begin(), selected.end());
	// row by row, as the text between them has it: the delimiter between a
	// row's cells, its line ending after it (GetTextWithoutEmptys: no ghost
	// row)
	QString text;
	int previous = -1;
	for (const QModelIndex &index : selected)
	{
		const int viewRow = m_modelRows.value(index.row(), -1);
		const int real = m_viewToReal[side].value(viewRow, -1);
		if (real < 0)
			continue;
		if (previous >= 0)
			text += real == previous ? QString(m_sides[side].props.delimiter)
				: rowEol(side, previous);
		text += cellText(side, viewRow, index.column());
		previous = real;
	}
	if (text.isEmpty())
		return;
	LineFiltersList filters;
	lm::copyLineFilters(&filters);
	filters.AddFilter(strutils::to_regex(text.toStdString()), true);
	lm::saveLineFilters(true, filters);
	rescan();
}

void TableCompareView::addLineDiffToSubstitutionFilters(int side)
{
	// (upstream: "Not clear what to do for a 3-way merge")
	if (side < 0 || m_paneCount != 2 || side >= m_paneCount)
		return;
	// the cell F4 selected, without moving on to the next one
	CurrentCell cell = m_curCell;
	if (!atCurrentCell(side) || cell.index < 0 || cell.diff < 0
		|| cell.diff >= static_cast<int>(m_blocks.size())
		|| cell.index >= static_cast<int>(diffCells(cell.diff).size()))
	{
		cell = computeLineDiff(side, false);
		if (cell.diff == -1)
		{
			lm::showInformation(this, tr("No differences found to add as substitution filter"));
			return;
		}
		// the status kept in step, the current difference left as it is
		if (cell.diff == m_current)
		{
			m_curCell = cell;
			updateStatus();
		}
	}
	selectCell(cell);
	const QString left = cellText(0, cell.viewRow, cell.column);
	const QString right = cellText(1, cell.viewRow, cell.column);
	if (left.isEmpty())
		return;
	const QString pair = QStringLiteral("\"%1\" <-> \"%2\"").arg(left, right);
	const String pattern = left.toStdString();
	const String replacement = right.toStdString();
	SubstitutionFiltersList filters;
	lm::copySubstitutionFilters(&filters);
	for (size_t f = 0; f < filters.GetCount(); ++f)
		if (filters.GetAt(f).pattern == pattern && filters.GetAt(f).replacement == replacement)
		{
			lm::showInformation(this, tr("The pair is already in the Substitution Filters list")
				+ QStringLiteral("\n\n") + pair);
			return;
		}
	if (!lm::askQuestion(this, tr("Add this change to Substitution Filters?")
			+ QStringLiteral("\n\n") + pair))
		return;
	filters.Add(pattern, replacement, false, true, false, true);
	filters.SetEnabled(true);
	lm::saveSubstitutionFilters(filters);
	rescan();
}

void TableCompareView::convertLineEndings(int side, const QString &eol)
{
	if (side < 0 || side >= m_paneCount)
		return;
	// CCrystalTextBuffer::applyEOLMode: a change only where a row that has
	// an ending has another
	Side &s = m_sides[side];
	bool changed = false;
	const int rows = static_cast<int>(s.rawLines.size());
	for (int row = 0; row < rows && !changed; ++row)
		changed = (row + 1 < rows || s.hadFinalEol) && rowEol(side, row) != eol;
	s.eol = eol;
	s.mixedEol = false;
	s.rowEols.fill(eol);
	// no step of the history: what an undo brings back ends so as well, and
	// the side stays modified
	const auto converted = [side, &eol, changed](QList<UndoEntry> &stack) {
		for (UndoEntry &entry : stack)
			if (entry.side == side)
			{
				entry.eols.fill(eol);
				entry.modified = entry.modified || changed;
			}
	};
	converted(m_undoStack);
	converted(m_redoStack);
	if (!changed)
		return;
	setSideModified(side, true);
	rescan();
}

void TableCompareView::buildConvertEolMenu(QMenu *menu, int side)
{
	if (side < 0 || side >= m_paneCount)
		side = activeSide();
	const Side &s = m_sides[side];
	const bool perLine = s.mixedEol || lm::allowMixedEol();
	const auto add = [&](const QString &text, const char *name, const QString &eol) {
		QAction *action = menu->addAction(text);
		action->setObjectName(QLatin1String(name));
		// OnUpdateConvertEolTo: the file's one marked, unless rows keep
		// their own
		action->setCheckable(true);
		action->setChecked(!perLine && eol == s.eol);
		connect(action, &QAction::triggered, this,
			[this, side, eol]() { convertLineEndings(side, eol); });
	};
	add(tr("&Windows (CRLF)"), "eolToWindows", QStringLiteral("\r\n"));
	add(tr("&Unix (LF)"), "eolToUnix", QStringLiteral("\n"));
	add(tr("&Mac (CR)"), "eolToMac", QStringLiteral("\r"));
}

void TableCompareView::buildCellMenu(int side, QMenu *menu)
{
	setActiveSide(side);
	const auto addItem = [menu](const QString &text, const QString &name, bool enabled,
		const QKeySequence &shortcut = QKeySequence()) {
		QAction *action = menu->addAction(text);
		action->setObjectName(name);
		action->setEnabled(enabled);
		if (!shortcut.isEmpty())
		{
			action->setShortcut(shortcut);
			action->setShortcutVisibleInContextMenu(true);
		}
		return action;
	};

	struct CopyItem
	{
		QString text;
		QString lines;
		int source;
		int target;
		QKeySequence shortcut;
	};
	const int last = m_paneCount - 1;
	const bool threeWay = m_paneCount == 3;
	const QKeySequence altLeft(Qt::ALT | Qt::Key_Left);
	const QKeySequence altRight(Qt::ALT | Qt::Key_Right);
	const QKeySequence altShiftLeft(Qt::ALT | Qt::SHIFT | Qt::Key_Left);
	const QKeySequence altShiftRight(Qt::ALT | Qt::SHIFT | Qt::Key_Right);
	const auto toMiddle = [&](int source) {
		return CopyItem{ tr("Copy to Middle"), tr("Copy Selected Lines to Middle"), source, 1, {} };
	};
	const auto fromMiddle = [&](int target) {
		return CopyItem{ tr("Copy from Middle"), tr("Copy Selected Lines from Middle"), 1, target, {} };
	};
	const auto toRight = [&](int source, const QKeySequence &key) {
		return CopyItem{ tr("C&opy to Right"), tr("Copy Selected Lines to Right"), source, last, key };
	};
	const auto fromRight = [&](int target, const QKeySequence &key) {
		return CopyItem{ tr("Copy fro&m Right"), tr("Copy Selected Lines from Right"), last, target, key };
	};
	const auto toLeft = [&](int source, const QKeySequence &key) {
		return CopyItem{ tr("Cop&y to Left"), tr("Copy Selected Lines to Left"), source, 0, key };
	};
	const auto fromLeft = [&](int target, const QKeySequence &key) {
		return CopyItem{ tr("Copy &from Left"), tr("Copy Selected Lines from Left"), 0, target, key };
	};
	QList<CopyItem> copies;
	if (!threeWay)
		copies = side == 0 ? QList<CopyItem>{ toRight(0, altRight), fromRight(0, altShiftLeft) }
			: QList<CopyItem>{ toLeft(last, altLeft), fromLeft(last, altShiftRight) };
	else if (side == 0)
		copies = { toMiddle(0), toRight(0, {}), fromMiddle(0), fromRight(0, {}) };
	else if (side == 1)
		copies = { toLeft(1, altLeft), toRight(1, altRight), fromLeft(1, altShiftRight),
			fromRight(1, altShiftLeft) };
	else
		copies = { toMiddle(last), toLeft(last, {}), fromMiddle(last), fromLeft(last, {}) };

	// OnUpdateX2Y: by the selection's rows, or the current cell's difference
	const QModelIndex current = m_tables[side]->currentIndex();
	const int currentRow = current.isValid() ? m_modelRows.value(current.row(), -1) : -1;
	const bool inDiff = m_current >= 0 || diffAtRow(currentRow) >= 0;
	bool copyable = inDiff;
	if (hasCellSelection(side))
	{
		int firstDiff = -1;
		int lastDiff = -1;
		copyable = selectedDiffs(side, &firstDiff, &lastDiff);
	}
	const auto itemName = [](const char *what, int source, int target) {
		return QStringLiteral("%1_%2_%3").arg(QLatin1String(what)).arg(source).arg(target);
	};
	for (const CopyItem &item : copies)
	{
		QAction *action = addItem(item.text, itemName("cellCopy", item.source, item.target),
			copyable, item.shortcut);
		const int source = item.source;
		const int target = item.target;
		connect(action, &QAction::triggered, this,
			[this, source, target]() { copyCurrentDiff(source, target); });
	}
	menu->addSeparator();
	for (const CopyItem &item : copies)
	{
		QAction *action = addItem(item.lines, itemName("cellCopyLines", item.source, item.target),
			copyable);
		const int source = item.source;
		const int target = item.target;
		connect(action, &QAction::triggered, this,
			[this, source, target]() { copyLines(source, target); });
	}
	menu->addSeparator();

	const auto addToClipboard = [&](const QString &text, int pane, Qt::Key key) {
		QAction *action = addItem(text, QStringLiteral("cellDiffToClipboard_%1").arg(pane),
			inDiff, QKeySequence(Qt::CTRL | key));
		connect(action, &QAction::triggered, this,
			[this, pane]() { copySelectedDiffToClipboard(pane); });
	};
	addToClipboard(tr("Copy Selected Diff (Left) to Clipboard"), 0, Qt::Key_1);
	if (threeWay)
	{
		addToClipboard(tr("Copy Selected Diff (Middle) to Clipboard"), 1, Qt::Key_2);
		addToClipboard(tr("Copy Selected Diff (Right) to Clipboard"), 2, Qt::Key_3);
	}
	else
	{
		addToClipboard(tr("Copy Selected Diff (Right) to Clipboard"), 1, Qt::Key_2);
	}
	menu->addSeparator();

	QAction *lineDiff = addItem(tr("Select Line &Difference"),
		QStringLiteral("cellSelectLineDiff"), true, QKeySequence(Qt::Key_F4));
	connect(lineDiff, &QAction::triggered, this, [this]() { selectLineDiff(false); });

	QMenu *filters = menu->addMenu(tr("Add to &Filters"));
	QAction *display = filters->addAction(tr("Add to &Display Filter"));
	display->setObjectName(QStringLiteral("addToDisplayFilter"));
	connect(display, &QAction::triggered, this,
		[this, side]() { addCellToDisplayFilter(side); });
	QAction *lineFilter = filters->addAction(tr("Add to &Line Filters"));
	lineFilter->setObjectName(QStringLiteral("addToLineFilters"));
	lineFilter->setEnabled(current.isValid() && !threeWay);
	connect(lineFilter, &QAction::triggered, this,
		[this, side]() { addSelectionToLineFilters(side); });
	QAction *substitution = filters->addAction(tr("Add to Substitution &Filters"));
	substitution->setObjectName(QStringLiteral("addToSubstitutionFilters"));
	substitution->setEnabled(!threeWay);
	connect(substitution, &QAction::triggered, this,
		[this, side]() { addLineDiffToSubstitutionFilters(side); });
	menu->addSeparator();

	QAction *undoItem = addItem(tr("&Undo"), QStringLiteral("cellUndo"), !m_undoStack.isEmpty());
	connect(undoItem, &QAction::triggered, this, &TableCompareView::undo);
	QAction *redoItem = addItem(tr("&Redo"), QStringLiteral("cellRedo"), !m_redoStack.isEmpty());
	connect(redoItem, &QAction::triggered, this, &TableCompareView::redo);

	// upstream's Open submenu (a table is its text view); of it, the
	// external editor of Options > System
	menu->addSeparator();
	QMenu *open = menu->addMenu(tr("Op&en"));
	QAction *withEditor = open->addAction(tr("With &External Editor"));
	withEditor->setObjectName(QStringLiteral("cellOpenWithEditor"));
	withEditor->setShortcut(QKeySequence(Qt::CTRL | Qt::ALT | Qt::Key_E));
	withEditor->setShortcutVisibleInContextMenu(true);
	withEditor->setEnabled(!m_sides[side].path.isEmpty());
	connect(withEditor, &QAction::triggered, this, [this, side]() { openWithExternalEditor(side); });
}

void TableCompareView::openWithExternalEditor(int side)
{
	if (side < 0 || side >= m_paneCount)
		side = activeSide();
	const Side &s = m_sides[side];
	if (s.path.isEmpty())
		return;
	// the row of the current cell, the next one of the file's own when it
	// is a filler, and the line it starts on: rows of quoted line breaks
	// take more than one
	int realRow = -1;
	const int modelRow = m_tables[side]->currentIndex().row();
	for (int r = qMax(0, modelRow); r < m_modelRows.size() && realRow < 0; ++r)
		realRow = m_viewToReal[side].value(m_modelRows.at(r), -1);
	if (realRow < 0)
		realRow = qMax(0, static_cast<int>(s.rawLines.size()) - 1);
	int line = 1;
	for (int r = 0; r < realRow && r < s.rawLines.size(); ++r)
		line += static_cast<int>(s.rawLines.at(r).count(QLatin1Char('\n'))) + 1;
	lm::openInExternalEditor(this, s.path, line);
}

void TableCompareView::selectCellsForTest(int side, int fromRow, int fromColumn, int toRow,
	int toColumn)
{
	// the grid takes the focus, as a click on a cell gives it: in a window
	// that is active another grid may have it, and activeSide() goes by it
	m_tables[side]->setFocus(Qt::OtherFocusReason);
	setActiveSide(side);
	QItemSelectionModel *selection = m_tables[side]->selectionModel();
	selection->clearSelection();
	selection->setCurrentIndex(m_models[side]->index(fromRow, fromColumn),
		QItemSelectionModel::NoUpdate);
	selection->select(QItemSelection(m_models[side]->index(fromRow, fromColumn),
		m_models[side]->index(toRow, toColumn)), QItemSelectionModel::Select);
}

void TableCompareView::copyCurrentDiff(int sourceSide, int targetSide)
{
	const int target = targetSide >= 0 ? targetSide : 1 - sourceSide;
	if (sourceSide < 0 || sourceSide >= m_paneCount || target < 0
		|| target >= m_paneCount || target == sourceSide)
		return;
	if (copySelectedCells(sourceSide, target))
		return;
	// upstream's OnX2Y: with no current difference, the one the cursor is
	// in, and none when it is in none
	if (m_current < 0)
	{
		const QModelIndex index = m_tables[activeSide()]->currentIndex();
		if (index.isValid())
			setCurrentDiff(diffAtRow(m_modelRows.value(index.row(), -1)));
	}
	if (m_current < 0 || m_current >= static_cast<int>(m_blocks.size()))
		return;
	const Block block = m_blocks[m_current];
	pushUndo(captureEntry(target, block.viewBegin));
	spliceRows(block, sourceSide, target);
	m_sides[target].cells.clear();
	for (const QString &line : m_sides[target].rawLines)
		m_sides[target].cells.push_back(splitRow(line, m_sides[target].props));
	setSideModified(target, true);

	const int wasViewBegin = block.viewBegin;
	QString error;
	runDiff(&error);
	rebuildModel();
	// ListCopy's FlushAndRescan tells when the files are now identical
	emit rescanned();
	// land on the next difference below the merged spot
	setCurrentDiff(-1);
	for (int b = 0; b < static_cast<int>(m_blocks.size()); ++b)
		if (!m_blocks[b].trivial && m_blocks[b].viewBegin >= wasViewBegin
			&& !blockFiltered(b))
		{
			gotoDiff(b);
			return;
		}
	updateStatus();
}

void TableCompareView::spliceRows(const Block &block, int sourceSide, int targetSide)
{
	// the rows take their line endings along
	QStringList newLines;
	QStringList newEols;
	for (int row = block.begin[sourceSide];
		row <= block.end[sourceSide]
			&& row < m_sides[sourceSide].rawLines.size(); ++row)
	{
		newLines.append(m_sides[sourceSide].rawLines.at(qMax(0, row)));
		newEols.append(rowEol(sourceSide, qMax(0, row)));
	}

	QStringList &lines = m_sides[targetSide].rawLines;
	QStringList &eols = m_sides[targetSide].rowEols;
	const int first = block.begin[targetSide];
	const int count = qMax(0, block.end[targetSide] - block.begin[targetSide] + 1);
	for (int k = 0; k < count; ++k)
	{
		lines.removeAt(first);
		eols.removeAt(first);
	}
	for (int k = 0; k < newLines.size(); ++k)
	{
		lines.insert(first + k, newLines.at(k));
		eols.insert(first + k, newEols.at(k));
	}
}

bool TableCompareView::canAutoMerge() const
{
	return m_paneCount == 3 && !isModified() && !m_autoMerged;
}

void TableCompareView::updateAutoMergeAction()
{
	if (m_actAutoMerge != nullptr)
		m_actAutoMerge->setEnabled(canAutoMerge());
}

void TableCompareView::autoMergeActive()
{
	if (canAutoMerge())
		autoMerge(activeSide());
}

void TableCompareView::autoMerge(int dst)
{
	using lm::automerge::Result;
	if (m_paneCount < 3 || dst < 0 || dst > 2)
		return;
	const int base = 2 - dst;
	// the encoding and the line ending style (DoMergeValue), neither
	// marked modified nor undoable, as upstream's setEncoding and
	// SetCRLFMode
	const auto encoding = [this](int side) {
		return std::make_tuple(m_sides[side].unicoding, m_sides[side].codepage, m_sides[side].bom);
	};
	const auto [encodingResult, mergedEncoding] =
		lm::automerge::mergeValue(encoding(0), encoding(1), encoding(2), dst);
	if (encodingResult == Result::Merged)
	{
		std::tie(m_sides[dst].unicoding, m_sides[dst].codepage, m_sides[dst].bom) = mergedEncoding;
		updateHeader(dst);
	}
	lm::automerge::reportEncodingMerge(this, encodingResult);
	const auto eolStyle = [this](int side) {
		return std::make_pair(m_sides[side].eol, m_sides[side].mixedEol);
	};
	const auto [eolResult, mergedEol] =
		lm::automerge::mergeValue(eolStyle(0), eolStyle(1), eolStyle(2), dst);
	if (eolResult == Result::Merged)
	{
		m_sides[dst].eol = mergedEol.first;
		m_sides[dst].mixedEol = mergedEol.second;
		updateHeader(dst);
	}
	lm::automerge::reportEolMerge(this, eolResult);

	// bottom up, the rows of the blocks below staying where they are; one
	// undoable step
	const UndoEntry before = captureEntry(dst, 0);
	int merged = 0;
	int conflicts = 0;
	for (int b = static_cast<int>(m_blocks.size()) - 1; b >= 0; --b)
	{
		const Block &block = m_blocks[b];
		if (block.trivial)
			continue;
		const int source = lm::automerge::mergeableSource(block.op, dst);
		if (source >= 0)
		{
			spliceRows(block, source, dst);
			++merged;
		}
		if (block.op == OP_DIFF)
			++conflicts;
	}
	if (merged > 0)
	{
		pushUndo(before);
		m_sides[dst].cells.clear();
		for (const QString &line : m_sides[dst].rawLines)
			m_sides[dst].cells.push_back(splitRow(line, m_sides[dst].props));
		setSideModified(dst, true);
		// FlushAndRescan
		QString error;
		runDiff(&error);
		rebuildModel();
		setCurrentDiff(-1);
		m_autoMerged = true;
		emit rescanned();
	}
	// FirstSignificant3wayDiff(THREEWAYDIFFTYPE_CONFLICT)
	bool conflictShown = false;
	for (int b = 0; b < static_cast<int>(m_blocks.size()) && !conflictShown; ++b)
		if (m_blocks[b].op == OP_DIFF && !m_blocks[b].trivial)
		{
			gotoDiff(b);
			conflictShown = true;
		}
	if (!conflictShown)
		updateStatus();
	updateAutoMergeAction();
	lm::automerge::reportCompleted(this, base, merged, conflicts);
}

void TableCompareView::copyAllToRight()
{
	if (!lm::askCopyAllDiffs(this))
		return;
	const int target = qMin(activeSide() + 1, m_paneCount - 1);
	copyAllFrom(target - 1, target);
}

void TableCompareView::copyAllToLeft()
{
	if (!lm::askCopyAllDiffs(this))
		return;
	const int target = qMax(activeSide() - 1, 0);
	copyAllFrom(target + 1, target);
}

void TableCompareView::copyAllFrom(int sourceSide, int targetSide)
{
	const int target = targetSide >= 0 ? targetSide : 1 - sourceSide;
	if (sourceSide < 0 || sourceSide >= m_paneCount || target < 0
		|| target >= m_paneCount || target == sourceSide)
		return;
	// CMergeDoc::CopyMultipleList: not with hidden lines among the
	// differences to copy
	if (hasInvisibleLines(0, static_cast<int>(m_blocks.size()) - 1))
	{
		lm::showError(this, tr("Merging/copying differences that contain hidden lines is "
			"not currently supported.\n\nPlease clear the display filter or adjust the "
			"filter settings to show all lines before merging."));
		return;
	}
	pushUndo(captureEntry(target, 0));
	m_sides[target].rawLines = m_sides[sourceSide].rawLines;
	m_sides[target].rowEols.clear();
	for (int row = 0; row < m_sides[sourceSide].rawLines.size(); ++row)
		m_sides[target].rowEols.append(rowEol(sourceSide, row));
	// the rows read by the target's own delimiter and quote
	m_sides[target].cells.clear();
	for (const QString &line : m_sides[target].rawLines)
		m_sides[target].cells.push_back(splitRow(line, m_sides[target].props));
	setSideModified(target, true);
	QString error;
	runDiff(&error);
	rebuildModel();
	setCurrentDiff(-1);
	updateStatus();
	// CopyMultipleList's FlushAndRescan tells when the files are now
	// identical
	emit rescanned();
}

void TableCompareView::refreshByUser()
{
	// WinMerge's Rescan starts with CheckFileChanged; a Yes there has
	// reloaded the files by the time the comparison runs
	emit aboutToRescan();
	recompare();
	emit rescanned();
}

void TableCompareView::rescan()
{
	recompare();
	emit rescanned();
}

void TableCompareView::refreshLineDifferences()
{
	for (int side = 0; side < m_paneCount; ++side)
		m_tables[side]->viewport()->update();
}

bool TableCompareView::encodingsDiffer() const
{
	for (int side = 1; side < m_paneCount; ++side)
		if (m_sides[side].unicoding != m_sides[0].unicoding
			|| m_sides[side].codepage != m_sides[0].codepage
			|| m_sides[side].bom != m_sides[0].bom)
			return true;
	return false;
}

QString TableCompareView::changedPathOnDisk() const
{
	for (int side = 0; side < m_paneCount; ++side)
	{
		const Side &s = m_sides[side];
		if (lm::fileChangedOnDisk(s.path, s.stamp) == lm::FileChange::Changed)
			return s.path;
	}
	return QString();
}

bool TableCompareView::reload(QString *error)
{
	// refuse before touching anything: a side already replaced could not
	// be put back (WinMerge closes the comparison at this point instead)
	for (int side = 0; side < m_paneCount; ++side)
	{
		const Side &s = m_sides[side];
		// an untitled side starts over empty
		if (!s.path.isEmpty() && !QFile(s.path).open(QIODevice::ReadOnly))
		{
			if (error != nullptr)
				*error = tr("cannot open %1").arg(s.path);
			return false;
		}
	}

	const bool wasModified = isModified();
	// MoveOnLoad(nActivePane, pt.y): back to the current row afterwards
	const int activeSide = this->activeSide();
	const int currentRow = m_tables[activeSide]->currentIndex().row();
	const bool compared = compare(paths(), error);
	m_actSave->setEnabled(isModified());
	if (wasModified != isModified())
		emit modifiedChanged(isModified());
	if (compared && currentRow >= 0 && m_models[activeSide]->rowCount() > 0)
	{
		const QModelIndex index = m_models[activeSide]->index(
			qMin(currentRow, m_models[activeSide]->rowCount() - 1), 0);
		m_tables[activeSide]->setCurrentIndex(index);
		m_tables[activeSide]->scrollTo(index, QAbstractItemView::PositionAtCenter);
	}
	return compared;
}

void TableCompareView::recompare()
{
	QString error;
	runDiff(&error);
	rebuildModel();
	setCurrentDiff(-1);
	updateStatus();
}

QList<int> TableCompareView::modifiedSideIndexes() const
{
	QList<int> sides;
	for (int side = 0; side < m_paneCount; ++side)
		if (m_sides[side].modified)
			sides.append(side);
	return sides;
}

bool TableCompareView::isModified() const
{
	for (int side = 0; side < m_paneCount; ++side)
		if (m_sides[side].modified)
			return true;
	return false;
}

void TableCompareView::setSideModified(int side, bool modified)
{
	const bool was = isModified();
	m_sides[side].modified = modified;
	m_actSave->setEnabled(isModified());
	updateAutoMergeAction();
	updateStatus();
	if (was != isModified())
		emit modifiedChanged(isModified());
}

QStringList TableCompareView::paths() const
{
	QStringList files;
	for (int side = 0; side < m_paneCount; ++side)
		files.append(m_sides[side].path);
	return files;
}

QString TableCompareView::tabTitle() const
{
	const auto name = [this](int side) {
		if (!m_descriptions[side].isEmpty())
			return m_descriptions[side];
		return m_sides[side].path.isEmpty() ? untitledName(side)
			: QFileInfo(m_sides[side].path).fileName();
	};
	QStringList names;
	for (int side = 0; side < m_paneCount; ++side)
		names.append(name(side));
	return names.join(QString::fromUtf8(" \xE2\x86\x94 "));
}

void TableCompareView::setSideDescription(int side, const QString &description)
{
	if (side < 0 || side >= m_paneCount)
		return;
	m_descriptions[side] = description;
	updateHeader(side);
}

bool TableCompareView::saveModified(QString *error)
{
	bool savedAny = false;
	for (int side = 0; side < m_paneCount; ++side)
	{
		Side &s = m_sides[side];
		if (!s.modified)
			continue;

		// an untitled side asks for a name on its first save
		if (s.path.isEmpty())
		{
			const QString chosen = lm::askSaveAsPath(this, tr("Save As"));
			if (chosen.isEmpty())
			{
				if (error != nullptr)
					*error = tr("save canceled");
				return false;
			}
			s.path = chosen;
			emit pathsChanged();
		}

		// WinMerge's DoSave: writing over a file another application
		// changed since it was loaded here asks first; No leaves the file
		// and this side's unsaved changes as they are
		if (lm::fileChangedOnDisk(s.path, s.stamp) == lm::FileChange::Changed
			&& !lm::askOverwriteChangedFile(this, s.path))
			continue;

		// the command line's output path takes what is saved, and the
		// side goes on with it once written (DoSave's m_strSaveAsPath)
		const QString target = m_saveAsPath.isEmpty() ? s.path : m_saveAsPath;
		const QDateTime originalTime = lm::timeToPreserve(target);
		// DoSave's CreateBackup, as Options > Backup Files says
		if (!lm::createBackup(this, false, target))
		{
			if (error != nullptr)
				*error = tr("save canceled");
			return false;
		}

		UniStdioFile file;
		if (!file.OpenCreate(target.toStdString()))
		{
			if (error != nullptr)
				*error = tr("cannot write %1").arg(target);
			return false;
		}
		file.SetUnicoding(static_cast<ucr::UNICODESET>(s.unicoding));
		file.SetCodepage(s.codepage);
		file.SetBom(s.bom);
		file.WriteBom();
		// each row ends as the file does, or as its own in a file of
		// mixed endings
		for (int i = 0; i < s.rawLines.size(); ++i)
		{
			file.WriteString(s.rawLines.at(i).toStdString());
			if (i + 1 < s.rawLines.size() || s.hadFinalEol)
				file.WriteString(rowEol(side, i).toStdString());
		}
		file.Close();
		lm::restoreFileTime(target, originalTime);
		if (target != s.path)
		{
			s.path = target;
			updateHeader(side);
			emit pathsChanged();
		}
		// what is on disk now is this side's content: no change to report
		s.stamp = lm::fileStamp(s.path);
		setSideModified(side, false);
		++m_saveSerial[side]; // older snapshots no longer match the disk
		savedAny = true;
	}
	if (savedAny)
		emit fileSaved(paths(), m_diffCount);
	return true;
}
