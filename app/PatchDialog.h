// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "PatchTool.h"

#include <QDialog>

class QCheckBox;
class QComboBox;
class QGroupBox;
class QPushButton;
class QToolButton;
class WindowListWidget;

/**
 * WinMerge's "Patch Generator" dialog (CPatchDlg, PatchDlg.cpp): the
 * comparisons the patch takes, or two files or folders typed or browsed
 * for, the file it goes to, its format and what follows it. Every field
 * keeps WinMerge's history, and the options are saved as the dialog is
 * accepted.
 */
class PatchDialog : public QDialog
{
	Q_OBJECT
public:
	explicit PatchDialog(QWidget *parent = nullptr);

	/** AddItem: a pair the list shows, before the dialog opens. */
	void addItem(const lm::PatchFiles &item);
	/** The pairs: the list's, and the two files typed when no row is
	    checked, once the dialog was accepted. */
	int itemCount() const { return int(m_items.size()); }
	QList<lm::PatchFiles> items() const { return m_items; }
	/** What was chosen, once the dialog was accepted. */
	lm::PatchSettings settings() const { return m_settings; }

	/** The fields, for tests. */
	QComboBox *file1Field() const { return m_file1; }
	QComboBox *file2Field() const { return m_file2; }
	QComboBox *resultField() const { return m_result; }
	QComboBox *styleField() const { return m_style; }
	QComboBox *contextField() const { return m_context; }
	WindowListWidget *listForTest() const { return m_list; }
	/** A file typed in a path field as the user types it. */
	void typeFileForTest(int field, const QString &text);
	/** OnInitDialog, without the dialog shown. */
	void initializeForTest() { initialize(); }
	void swapForTest() { swapFiles(); }
	void defaultsForTest() { setDefaults(); }

	void accept() override;

protected:
	void showEvent(QShowEvent *event) override;
	bool eventFilter(QObject *watched, QEvent *event) override;

private:
	/** OnInitDialog's work, once the items are in. */
	void initialize();
	void loadSettings();
	/** UpdateSettings: the fields from the members, the style and the
	    context picked, the context's field on for the styles that have
	    context. */
	void updateSettings();
	void saveSettings();
	/** UpdateEditControls: the two files from the checked rows. */
	void updateEditControls();
	/** A file typed, picked or dropped in one field while rows are
	    checked: the other field emptied and every row cleared. */
	void fileEdited(int field);
	void browseFile(int field, bool folder);
	void browseResult();
	void swapFiles();
	void styleChanged();
	void setDefaults();
	void selectContext(const QString &text);
	int checkedCount() const;

	WindowListWidget *m_list = nullptr;
	QComboBox *m_file1 = nullptr;
	QComboBox *m_file2 = nullptr;
	QComboBox *m_result = nullptr;
	QComboBox *m_style = nullptr;
	QComboBox *m_context = nullptr;
	QCheckBox *m_copyToClipboard = nullptr;
	QCheckBox *m_appendFile = nullptr;
	QCheckBox *m_includeCmdLine = nullptr;
	QCheckBox *m_openToEditor = nullptr;

	QList<lm::PatchFiles> m_items;
	lm::PatchSettings m_settings;
	/** The members the fields were last set from (DDX). */
	QString m_file1Text;
	QString m_file2Text;
	QString m_resultText;
	bool m_initialized = false;
	bool m_updatePending = false;
};
