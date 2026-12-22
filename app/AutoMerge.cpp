// SPDX-License-Identifier: GPL-3.0-or-later
#include "AutoMerge.h"

#include <array>
#include <QCoreApplication>

#include "DiffList.h"
#include "MessageBoxes.h"

namespace lm::automerge
{

int mergeableSource(int op, int dst)
{
	switch (dst)
	{
	case 0:
	case 2:
		if (op == OP_2NDONLY)
			return 1;
		return -1;
	case 1:
		if (op == OP_1STONLY || op == OP_2NDONLY)
			return 0;
		else if (op == OP_3RDONLY)
			return 2;
		return -1;
	default:
		return -1;
	}
}

bool sourcesMatchEngineForTest()
{
	for (const int op : { OP_NONE, OP_1STONLY, OP_2NDONLY, OP_3RDONLY, OP_DIFF, OP_TRIVIAL })
		for (int dst = 0; dst < 3; ++dst)
		{
			DiffList list;
			DIFFRANGE range;
			range.op = static_cast<OP_TYPE>(op);
			list.AddDiff(range);
			if (mergeableSource(op, dst) != list.GetMergeableSrcIndex(0, dst))
				return false;
		}
	return true;
}

QString paneRoles(int basePane)
{
	// GetMergePaneMapping: base, theirs and mine by the base pane
	struct Panes
	{
		int base;
		int theirs;
		int mine;
	};
	static constexpr std::array<Panes, 3> mappings = { {
		{ 0, 1, 2 },
		{ 1, 0, 2 },
		{ 2, 1, 0 },
	} };
	const Panes &panes = mappings[basePane >= 0 && basePane < 3 ? basePane : 1];
	QString labels[3];
	labels[panes.base] = QCoreApplication::translate("AutoMerge", "Base File");
	labels[panes.theirs] = QCoreApplication::translate("AutoMerge", "Theirs File");
	labels[panes.mine] = QCoreApplication::translate("AutoMerge", "Mine File");
	return QCoreApplication::translate("AutoMerge", "Pane roles: Left=%1, Middle=%2, Right=%3")
		.arg(labels[0], labels[1], labels[2]);
}

void reportEncodingMerge(QWidget *parent, Result result)
{
	if (result == Result::Merged)
		showInformation(parent, QCoreApplication::translate("AutoMerge", "Codepage change merged."));
	else if (result == Result::Conflict)
		showInformation(parent,
			QCoreApplication::translate("AutoMerge", "Codepage changes are conflicting."));
}

void reportEolMerge(QWidget *parent, Result result)
{
	if (result == Result::Merged)
		showInformation(parent, QCoreApplication::translate("AutoMerge", "EOL change merged."));
	else if (result == Result::Conflict)
		showInformation(parent, QCoreApplication::translate("AutoMerge", "EOL changes are conflicting."));
}

QString completedText(int basePane, int merged, int conflicts)
{
	return QCoreApplication::translate("AutoMerge",
		"Automatic merge completed.\n\n%1\n\nAutomatic merges: %2\nUnresolved conflicts: %3")
		.arg(paneRoles(basePane)).arg(merged).arg(conflicts);
}

void reportCompleted(QWidget *parent, int basePane, int merged, int conflicts)
{
	showInformation(parent, completedText(basePane, merged, conflicts));
}

} // namespace lm::automerge
