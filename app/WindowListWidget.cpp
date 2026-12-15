// SPDX-License-Identifier: GPL-3.0-or-later
#include "WindowListWidget.h"

#include <QKeyEvent>
#include <QMouseEvent>
#include <QSignalBlocker>
#include <QStyle>
#include <QStyleOptionViewItem>

WindowListWidget::WindowListWidget(QWidget *parent)
	: QListWidget(parent)
{
	setSelectionMode(QAbstractItemView::ExtendedSelection);
	setUniformItemSizes(true);
	connect(this, &QListWidget::itemChanged, this, &WindowListWidget::rowChanged);
}

void WindowListWidget::addRow(const QString &text, bool checked, const QIcon &icon)
{
	m_updating = true;
	auto *item = new QListWidgetItem(icon, text, this);
	item->setFlags(Qt::ItemIsEnabled | Qt::ItemIsSelectable | Qt::ItemIsUserCheckable);
	item->setCheckState(checked ? Qt::Checked : Qt::Unchecked);
	m_updating = false;
}

bool WindowListWidget::isRowChecked(int row) const
{
	const QListWidgetItem *it = item(row);
	return it != nullptr && it->checkState() == Qt::Checked;
}

void WindowListWidget::setRowChecked(int row, bool checked)
{
	if (QListWidgetItem *it = item(row))
	{
		m_updating = true;
		it->setCheckState(checked ? Qt::Checked : Qt::Unchecked);
		m_updating = false;
	}
}

int WindowListWidget::checkedCount() const
{
	int count = 0;
	for (int row = 0; row < this->count(); ++row)
		if (isRowChecked(row))
			++count;
	return count;
}

void WindowListWidget::rowChanged(QListWidgetItem *changed)
{
	if (m_updating)
		return;
	// OnItemChanged: the box of a selected row goes for every selected row
	if (changed->isSelected())
	{
		m_updating = true;
		for (QListWidgetItem *selected : selectedItems())
			selected->setCheckState(changed->checkState());
		m_updating = false;
	}
	emit checksChanged();
}

void WindowListWidget::keyPressEvent(QKeyEvent *event)
{
	// PreTranslateMessage: Ctrl+A (Command+A on the Mac) selects every row
	if (event->matches(QKeySequence::SelectAll))
	{
		selectAll();
		return;
	}
	QListWidget::keyPressEvent(event);
}

int WindowListWidget::checkBoxRowAt(const QPoint &pos)
{
	const QModelIndex index = indexAt(pos);
	if (!index.isValid())
		return -1;
	QStyleOptionViewItem option;
	initViewItemOption(&option);
	option.rect = visualRect(index);
	option.features |= QStyleOptionViewItem::HasCheckIndicator;
	option.icon = index.data(Qt::DecorationRole).value<QIcon>();
	if (!option.icon.isNull())
		option.features |= QStyleOptionViewItem::HasDecoration;
	const QRect box = style()->subElementRect(QStyle::SE_ItemViewItemCheckIndicator, &option, this);
	return box.contains(pos) ? index.row() : -1;
}

void WindowListWidget::mousePressEvent(QMouseEvent *event)
{
	const int row = event->button() == Qt::LeftButton
		? checkBoxRowAt(event->position().toPoint()) : -1;
	if (row < 0)
	{
		QListWidget::mousePressEvent(event);
		return;
	}
	// the box changes, the selection stays (Windows' list with check
	// boxes): rowChanged spreads it over the selection
	QListWidgetItem *it = item(row);
	it->setCheckState(it->checkState() == Qt::Checked ? Qt::Unchecked : Qt::Checked);
	event->accept();
}

void WindowListWidget::mouseReleaseEvent(QMouseEvent *event)
{
	// the press on a box did its work: no second change from the view
	if (event->button() == Qt::LeftButton && checkBoxRowAt(event->position().toPoint()) >= 0)
	{
		event->accept();
		return;
	}
	QListWidget::mouseReleaseEvent(event);
}

void WindowListWidget::mouseDoubleClickEvent(QMouseEvent *event)
{
	// a double click on a box is two clicks on it
	const int row = event->button() == Qt::LeftButton
		? checkBoxRowAt(event->position().toPoint()) : -1;
	if (row >= 0)
	{
		mousePressEvent(event);
		return;
	}
	QListWidget::mouseDoubleClickEvent(event);
}
