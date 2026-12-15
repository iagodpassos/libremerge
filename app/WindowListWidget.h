// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <QListWidget>

/**
 * WinMerge's CWindowListCtrl (WindowListCtrl.cpp): the list of the
 * comparisons a patch or a report takes, a check box on each, and the
 * compare's image. Ctrl+A selects every row, and ticking or clearing the
 * box of a selected row does the same to every selected row. A click on a
 * box leaves the selection as it is, as in Windows' list.
 */
class WindowListWidget : public QListWidget
{
	Q_OBJECT
public:
	explicit WindowListWidget(QWidget *parent = nullptr);

	/** A row: its text, its box and its image (none when null). */
	void addRow(const QString &text, bool checked, const QIcon &icon);
	bool isRowChecked(int row) const;
	void setRowChecked(int row, bool checked);
	int checkedCount() const;

signals:
	/** A row's box changed, by the user (once for a selection). */
	void checksChanged();

protected:
	void keyPressEvent(QKeyEvent *event) override;
	void mousePressEvent(QMouseEvent *event) override;
	void mouseReleaseEvent(QMouseEvent *event) override;
	void mouseDoubleClickEvent(QMouseEvent *event) override;

private:
	/** The row whose check box is under pos, or -1. */
	int checkBoxRowAt(const QPoint &pos);
	void rowChanged(QListWidgetItem *item);

	bool m_updating = false;
};
