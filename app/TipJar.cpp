// SPDX-License-Identifier: GPL-3.0-or-later
#include "TipJar.h"

#include <QCoreApplication>
#include <QHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QPointer>
#include <QWidget>

#include <memory>

#ifdef Q_OS_MACOS
// StoreTips.swift
extern "C" {
typedef void (*LMTipsLoaded)(void *context, const char *json, const char *error);
typedef void (*LMTipBought)(void *context, int status, const char *message);
typedef void (*LMTipFinished)(const char *id);
bool lm_tips_can_pay(void);
void lm_tips_load(const char *ids, void *context, LMTipsLoaded done);
void lm_tips_purchase(const char *id, void *view, void *context, LMTipBought done);
void lm_tips_listen(LMTipFinished finished);
}
#endif

namespace lm
{

namespace
{

std::optional<TipBackend> &backendForTest()
{
	static std::optional<TipBackend> backend;
	return backend;
}

/** The tips found, in tipProductIds()'s order, the others left out. */
QList<Tip> inOrder(const QList<Tip> &found)
{
	QHash<QString, Tip> byId;
	for (const Tip &tip : found)
		byId.insert(tip.id, tip);
	QList<Tip> tips;
	for (const QString &id : tipProductIds())
		if (byId.contains(id))
			tips.append(byId.value(id));
	return tips;
}

#ifdef Q_OS_MACOS
/** A call to the App Store under way: whom to answer. */
struct LoadCall
{
	QPointer<QObject> receiver;
	std::function<void(const QList<Tip> &, const QString &)> done;
};

struct PurchaseCall
{
	QPointer<QObject> receiver;
	std::function<void(TipOutcome, const QString &)> done;
};

/** Run what on Qt's main thread, StoreKit answering on any. */
void onMainThread(std::function<void()> what)
{
	QMetaObject::invokeMethod(QCoreApplication::instance(), std::move(what), Qt::QueuedConnection);
}

void tipsLoaded(void *context, const char *json, const char *error)
{
	std::shared_ptr<LoadCall> call(static_cast<LoadCall *>(context));
	QList<Tip> found;
	const QJsonArray array = QJsonDocument::fromJson(QByteArray(json ? json : "")).array();
	for (const QJsonValue &value : array)
	{
		const QJsonObject object = value.toObject();
		found.append({ object.value(QLatin1String("id")).toString(),
			object.value(QLatin1String("price")).toString() });
	}
	const QString message = error ? QString::fromUtf8(error) : QString();
	onMainThread([call, found, message]() {
		if (call->receiver)
			call->done(message.isEmpty() ? inOrder(found) : QList<Tip>(), message);
	});
}

void tipBought(void *context, int status, const char *message)
{
	std::shared_ptr<PurchaseCall> call(static_cast<PurchaseCall *>(context));
	TipOutcome outcome = TipOutcome::Failed;
	switch (status)
	{
	case 0:
	case 4: // paid all the same
		outcome = TipOutcome::Thanked;
		break;
	case 1:
		outcome = TipOutcome::Cancelled;
		break;
	case 2:
		outcome = TipOutcome::Pending;
		break;
	default:
		break;
	}
	const QString text = outcome == TipOutcome::Failed && message
		? QString::fromUtf8(message) : QString();
	onMainThread([call, outcome, text]() {
		if (call->receiver)
			call->done(outcome, text);
	});
}

void tipFinished(const char *id)
{
	const QString product = QString::fromUtf8(id);
	onMainThread([product]() { emit TipEvents::instance()->tipFinished(product); });
}
#endif

} // namespace

bool tipsAvailable()
{
	if (backendForTest())
		return true;
#ifdef Q_OS_MACOS
	static const bool store = qEnvironmentVariableIsSet("APP_SANDBOX_CONTAINER_ID");
	return store;
#else
	return false;
#endif
}

QStringList tipProductIds()
{
	return { QStringLiteral("org.libremerge.LibreMerge.tip.small"),
		QStringLiteral("org.libremerge.LibreMerge.tip.medium"),
		QStringLiteral("org.libremerge.LibreMerge.tip.large"),
		QStringLiteral("org.libremerge.LibreMerge.tip.huge") };
}

bool tipsCanBePaid()
{
	if (backendForTest())
		return backendForTest()->canPay;
#ifdef Q_OS_MACOS
	return lm_tips_can_pay();
#else
	return false;
#endif
}

void loadTips(QObject *receiver,
	std::function<void(const QList<Tip> &tips, const QString &error)> done)
{
	if (backendForTest())
	{
		QPointer<QObject> guard(receiver);
		backendForTest()->load([guard, done](const QList<Tip> &tips, const QString &error) {
			if (guard)
				done(inOrder(tips), error);
		});
		return;
	}
#ifdef Q_OS_MACOS
	const QByteArray ids = tipProductIds().join(QLatin1Char('\n')).toUtf8();
	lm_tips_load(ids.constData(), new LoadCall { receiver, std::move(done) }, tipsLoaded);
#else
	Q_UNUSED(receiver);
	done({}, QString());
#endif
}

void purchaseTip(QWidget *window, const QString &id, QObject *receiver,
	std::function<void(TipOutcome outcome, const QString &message)> done)
{
	if (backendForTest())
	{
		QPointer<QObject> guard(receiver);
		backendForTest()->purchase(id, [guard, done](TipOutcome outcome, const QString &message) {
			if (guard)
				done(outcome, message);
		});
		return;
	}
#ifdef Q_OS_MACOS
	void *view = window ? reinterpret_cast<void *>(window->window()->winId()) : nullptr;
	lm_tips_purchase(id.toUtf8().constData(), view,
		new PurchaseCall { receiver, std::move(done) }, tipBought);
#else
	Q_UNUSED(window);
	Q_UNUSED(id);
	Q_UNUSED(receiver);
	done(TipOutcome::Failed, QString());
#endif
}

void startTipListener()
{
	static bool started = false;
	if (started || backendForTest() || !tipsAvailable())
		return;
	started = true;
#ifdef Q_OS_MACOS
	lm_tips_listen(tipFinished);
#endif
}

TipEvents *TipEvents::instance()
{
	static TipEvents events;
	return &events;
}

void setTipsForTest(std::optional<TipBackend> backend)
{
	backendForTest() = std::move(backend);
}

} // namespace lm
