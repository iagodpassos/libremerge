// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <QDialog>
#include <QHash>

#include "TipJar.h"

class QLabel;
class QPushButton;

/**
 * Help > Support LibreMerge, in the Mac App Store edition: the tips of the
 * App Store, one button each with its price, and the thanks for one paid.
 * LibreMerge's own, WinMerge taking no money; a tip unlocks nothing.
 */
class TipJarDialog : public QDialog
{
	Q_OBJECT
public:
	explicit TipJarDialog(QWidget *parent = nullptr);

	/** The name of the tip of product id, as its button shows it. */
	static QString tipName(const QString &id);

	/** The line under the buttons: what the App Store answered. */
	QString statusForTest() const;

private:
	void load();
	void buy(const QString &id);
	void showOutcome(lm::TipOutcome outcome, const QString &message);
	void setStatus(const QString &text);
	void enableTips(bool enable);

	QHash<QString, QPushButton *> m_buttons;
	QLabel *m_status = nullptr;
	QPushButton *m_retry = nullptr;
	bool m_canPay = true;
};
