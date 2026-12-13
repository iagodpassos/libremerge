// SPDX-License-Identifier: GPL-3.0-or-later
#include "TipJarDialog.h"

#include <QDialogButtonBox>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QPushButton>
#include <QVBoxLayout>

TipJarDialog::TipJarDialog(QWidget *parent)
	: QDialog(parent)
{
	setWindowTitle(tr("Support LibreMerge"));

	auto *layout = new QVBoxLayout(this);
	auto *intro = new QLabel(tr("LibreMerge is free software, and every part of it is there "
		"for everyone. If it helps you, you can leave a tip to support its development. "
		"A tip unlocks nothing: it is a thank-you."), this);
	intro->setWordWrap(true);
	intro->setMaximumWidth(460);
	layout->addWidget(intro);

	auto *grid = new QGridLayout;
	const QStringList ids = lm::tipProductIds();
	for (int i = 0; i < ids.size(); ++i)
	{
		const QString &id = ids.at(i);
		auto *button = new QPushButton(tipName(id), this);
		button->setObjectName(QStringLiteral("tip_") + id.section(QLatin1Char('.'), -1));
		button->setAutoDefault(false);
		button->setEnabled(false);
		button->setMinimumHeight(48);
		connect(button, &QPushButton::clicked, this, [this, id]() { buy(id); });
		grid->addWidget(button, i / 2, i % 2);
		m_buttons.insert(id, button);
	}
	layout->addLayout(grid);

	m_status = new QLabel(this);
	m_status->setObjectName(QStringLiteral("tipStatus"));
	m_status->setWordWrap(true);
	m_status->setMaximumWidth(460);
	m_status->setTextInteractionFlags(Qt::TextSelectableByMouse);
	layout->addWidget(m_status);

	auto *bottom = new QHBoxLayout;
	m_retry = new QPushButton(tr("Try Again"), this);
	m_retry->setObjectName(QStringLiteral("tipRetry"));
	m_retry->setAutoDefault(false);
	m_retry->hide();
	connect(m_retry, &QPushButton::clicked, this, &TipJarDialog::load);
	bottom->addWidget(m_retry);
	auto *box = new QDialogButtonBox(QDialogButtonBox::Close, this);
	connect(box, &QDialogButtonBox::rejected, this, &QDialog::reject);
	bottom->addWidget(box);
	layout->addLayout(bottom);
	layout->setSizeConstraint(QLayout::SetFixedSize);

	// a tip approved later (Ask to Buy), while the window is open
	connect(lm::TipEvents::instance(), &lm::TipEvents::tipFinished, this,
		[this]() { showOutcome(lm::TipOutcome::Thanked, QString()); });

	load();
}

QString TipJarDialog::tipName(const QString &id)
{
	const QString size = id.section(QLatin1Char('.'), -1);
	if (size == QLatin1String("small"))
		return tr("Small Tip");
	if (size == QLatin1String("medium"))
		return tr("Medium Tip");
	if (size == QLatin1String("large"))
		return tr("Large Tip");
	return tr("Generous Tip");
}

QString TipJarDialog::statusForTest() const
{
	return m_status->text();
}

void TipJarDialog::load()
{
	m_retry->hide();
	enableTips(false);
	m_canPay = lm::tipsCanBePaid();
	setStatus(tr("Asking the App Store for the prices..."));
	lm::loadTips(this, [this](const QList<lm::Tip> &tips, const QString &error) {
		if (!error.isEmpty() || tips.isEmpty())
		{
			setStatus(error.isEmpty()
					? tr("The App Store has no tips for LibreMerge at the moment.")
					: tr("The App Store could not be reached: %1").arg(error));
			m_retry->show();
			return;
		}
		for (QPushButton *button : std::as_const(m_buttons))
			button->hide();
		for (const lm::Tip &tip : tips)
		{
			QPushButton *button = m_buttons.value(tip.id);
			button->setText(tipName(tip.id) + QLatin1Char('\n') + tip.price);
			button->show();
		}
		setStatus(m_canPay ? QString()
			: tr("Purchases are turned off on this Mac, in Screen Time's content "
				 "and privacy restrictions."));
		enableTips(true);
	});
}

void TipJarDialog::buy(const QString &id)
{
	enableTips(false);
	setStatus(tr("Waiting for the App Store..."));
	lm::purchaseTip(this, id, this, [this](lm::TipOutcome outcome, const QString &message) {
		showOutcome(outcome, message);
		enableTips(true);
	});
}

void TipJarDialog::showOutcome(lm::TipOutcome outcome, const QString &message)
{
	switch (outcome)
	{
	case lm::TipOutcome::Thanked:
		setStatus(tr("Thank you for your tip!"));
		break;
	case lm::TipOutcome::Cancelled:
		setStatus(QString());
		break;
	case lm::TipOutcome::Pending:
		setStatus(tr("Your tip is waiting for approval, and goes through once it is approved."));
		break;
	case lm::TipOutcome::Failed:
		setStatus(message.isEmpty() ? tr("The tip did not go through.")
									: tr("The tip did not go through: %1").arg(message));
		break;
	}
}

void TipJarDialog::setStatus(const QString &text)
{
	m_status->setText(text);
	m_status->setVisible(!text.isEmpty());
}

void TipJarDialog::enableTips(bool enable)
{
	for (QPushButton *button : std::as_const(m_buttons))
		button->setEnabled(enable && m_canPay);
}
