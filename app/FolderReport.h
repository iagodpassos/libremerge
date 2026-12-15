// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <QByteArray>
#include <QColor>
#include <QList>
#include <QString>
#include <QStringList>

/**
 * WinMerge's folder comparison report (Tools > Generate Report in the
 * folder window, DirCmpReport.cpp): the list as it shows, its visible
 * columns and rows, written as a comma or tab separated list, a simple
 * HTML table with the rows' colors and images, or a simple XML file.
 */
namespace lm
{

/** REPORT_TYPE (DirReportTypes.h), the options' numbers. */
enum class ReportType
{
	CommaList = 0,
	TabList = 1,
	SimpleHtml = 2,
	SimpleXml = 3,
};

/** What the report reads from the list (IListCtrl). */
struct FolderReportData
{
	struct Column
	{
		QString title; ///< the header's text
		QString key;   ///< the XML element, WDirHdr_ and upstream's name
	};
	struct Row
	{
		QStringList cells;  ///< the texts, in the columns' order
		QColor text;        ///< none for the default, black
		QColor background;
		int image = -1;     ///< the lm::DiffImage the row shows
		int indent = 0;     ///< its level in the tree
		bool parentFolder = false;
		/** The row's own file report, in linkFolder (Include file compare
		    report): its first cell links to it. */
		QString link; ///< the ".." row, which no report lists
	};
	QStringList roots;  ///< the folders compared, as they are shown
	QList<Column> columns;
	QList<Row> rows;
	QString linkFolder; ///< "<report>.files", relative to the report
};

/** "Compare %1 with %2", or "... and %3" for three (SetRootPaths). */
QString folderReportTitle(const QStringList &roots);
/** The report's time: the date and the time with its seconds, in the
    user's formats (locality::TimeString). */
QString reportTimeString();
/** The report's text, UTF-8, with lines ending in LF. */
QByteArray folderReportText(const FolderReportData &data, ReportType type, const QString &time);
/** The extension a report of that type takes (GetReportFileExtension). */
QString reportExtension(ReportType type);
/** The file filters of the Browse dialog for the style. */
QString reportFileFilter(ReportType type);

/** The style's name, as the dialog's list shows it. */
QString reportTypeName(ReportType type);

/** Write the report (GenerateReportToFile): its folder made, the file
    written over. False with the reason when it could not be. */
bool writeFolderReport(const FolderReportData &data, ReportType type, const QString &path,
	QString *error);
/** The report on the clipboard: its file, its text, and for HTML its
    markup (GenerateReportToClipboard). */
bool copyReportToClipboard(const QString &path, bool html);

} // namespace lm
