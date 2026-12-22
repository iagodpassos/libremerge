// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <utility>
#include <QString>

class QWidget;

/**
 * WinMerge's Merge > Auto Merge (CMergeDoc::DoAutoMerge,
 * MergeDocDiffCopy.cpp), the pieces the text, table and image windows
 * share. LibreMerge has no merge result pane: auto-merge works as
 * WinMerge's with that pane turned off (Settings/MergeResultPaneEnabled=0),
 * the destination pane taking the merge.
 */
namespace lm::automerge
{

/** CMergeDoc::DoMergeValue's outcome. */
enum class Result
{
	NoMergeNeeded,
	Merged,
	Conflict,
};

/** DiffList::GetMergeableSrcIndex on a difference's OP_*: the pane dst
    takes it from, -1 when it takes none (a conflict, an ignored
    difference, or a change of dst's base). */
int mergeableSource(int op, int dst);

/** Whether mergeableSource answers as the engine's DiffList for every
    OP_* and pane (for tests). */
bool sourcesMatchEngineForTest();

/** CMergeDoc::DoMergeValue, for the encoding and the line ending style. */
template<class T>
std::pair<Result, T> mergeValue(const T &left, const T &middle, const T &right, int dst)
{
	const bool equalAll = middle == left && middle == right && left == right;
	if (equalAll)
		return { Result::NoMergeNeeded, left };
	const bool conflict = middle != left && middle != right && left != right;
	if (conflict)
		return { Result::Conflict, left };
	switch (dst)
	{
	case 0:
		if (left == right)
			return { Result::Merged, middle };
		break;
	case 1:
		if (left == middle)
			return { Result::Merged, right };
		return { Result::Merged, left };
	case 2:
		if (left == right)
			return { Result::Merged, middle };
		break;
	}
	return { Result::NoMergeNeeded, left };
}

/** CMergeDoc::GetMergePaneRoles: "Pane roles: Left=..., Middle=...,
    Right=..." for the base pane (2 - dst). */
QString paneRoles(int basePane);

/** "Codepage change merged." or "Codepage changes are conflicting.";
    nothing when none was needed. */
void reportEncodingMerge(QWidget *parent, Result result);
/** "EOL change merged." or "EOL changes are conflicting.". */
void reportEolMerge(QWidget *parent, Result result);
/** "Automatic merge completed." with the pane roles and the counts
    (IDS_AUTO_MERGE), an information box: unattended, on the terminal. */
void reportCompleted(QWidget *parent, int basePane, int merged, int conflicts);
/** The text reportCompleted shows. */
QString completedText(int basePane, int merged, int conflicts);

} // namespace lm::automerge
