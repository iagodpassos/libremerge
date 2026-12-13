// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <QList>
#include <QObject>
#include <QString>
#include <QStringList>

#include <functional>
#include <optional>

class QWidget;

namespace lm
{

/** A tip of the Mac App Store edition: one of tipProductIds(), with its
    price as the App Store shows it in the user's country. */
struct Tip
{
	QString id;
	QString price;
};

/** How a tip's purchase ended. */
enum class TipOutcome
{
	Thanked,   // paid
	Cancelled, // the user closed the App Store's sheet
	Pending,   // waiting for approval (Ask to Buy)
	Failed,    // not paid: the message says why, when the App Store does
};

/** Whether this LibreMerge takes tips: the Mac App Store edition's, the one
    in the App Sandbox. LibreMerge's own (WinMerge takes no money): the
    others, of the dmg, Homebrew and Linux, have none. */
bool tipsAvailable();

/** The tips' product ids in App Store Connect, smallest first. */
QStringList tipProductIds();

/** Whether this Mac lets its user buy (Screen Time can forbid it). */
bool tipsCanBePaid();

/** Ask the App Store for the tips' prices: done gets those it has, in
    tipProductIds()'s order, or the error; later, on the main thread, and
    not at all once receiver is gone. */
void loadTips(QObject *receiver,
	std::function<void(const QList<Tip> &tips, const QString &error)> done);

/** Buy the tip of id, the App Store's sheet on window's window: done gets
    how it ended, as loadTips' done. */
void purchaseTip(QWidget *window, const QString &id, QObject *receiver,
	std::function<void(TipOutcome outcome, const QString &message)> done);

/** At startup: finish the tips the App Store hands over outside a purchase
    (one bought while LibreMerge was not running to its end, one approved by
    Ask to Buy), telling of them through TipEvents. */
void startTipListener();

/** Tells of a tip finished outside a purchase of LibreMerge's window. */
class TipEvents : public QObject
{
	Q_OBJECT
public:
	static TipEvents *instance();

signals:
	void tipFinished(const QString &id);
};

/** For tests: a store in place of the App Store's, with tipsAvailable()
    true; reset by nullopt. */
struct TipBackend
{
	std::function<void(std::function<void(const QList<Tip> &, const QString &)>)> load;
	std::function<void(const QString &id,
		std::function<void(TipOutcome, const QString &)>)> purchase;
	bool canPay = true;
};
void setTipsForTest(std::optional<TipBackend> backend);

} // namespace lm
