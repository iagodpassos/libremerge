// SPDX-License-Identifier: GPL-3.0-or-later
#include "FolderReport.h"
#include "Icons.h"

#include <QApplication>
#include <QBuffer>
#include <QClipboard>
#include <QCoreApplication>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QIcon>
#include <QLocale>
#include <QMimeData>
#include <QPixmap>
#include <QRegularExpression>
#include <QUrl>

#include <algorithm>
#include <map>

namespace
{

/** CMarkdown::Entities: the five characters XML and HTML reserve. */
QString entities(const QString &text)
{
	QString out;
	out.reserve(text.size());
	for (const QChar c : text)
	{
		switch (c.unicode())
		{
		case '&': out += QStringLiteral("&amp;"); break;
		case '"': out += QStringLiteral("&quot;"); break;
		case '\'': out += QStringLiteral("&apos;"); break;
		case '<': out += QStringLiteral("&lt;"); break;
		case '>': out += QStringLiteral("&gt;"); break;
		default: out += c; break;
		}
	}
	return out;
}

/** A cell of a separated list: in quotes when it holds the separator, as
    upstream; also when it holds a quote or a line break, which names here
    may have (not on Windows), its quotes doubled. */
QString separatedCell(const QString &text, const QString &separator)
{
	if (!text.contains(separator) && !text.contains(QLatin1Char('"'))
		&& !text.contains(QLatin1Char('\n')) && !text.contains(QLatin1Char('\r')))
		return text;
	QString quoted = text;
	quoted.replace(QLatin1Char('"'), QStringLiteral("\"\""));
	return QLatin1Char('"') + quoted + QLatin1Char('"');
}

/** paths::urlEncodeFileName: % and # only. */
QString urlEncoded(QString name)
{
	name.replace(QLatin1Char('%'), QStringLiteral("%25"));
	name.replace(QLatin1Char('#'), QStringLiteral("%23"));
	return name;
}

QString hexColor(const QColor &color)
{
	return QString::asprintf("#%02x%02x%02x", color.red(), color.green(), color.blue());
}

/** GetIconPNGData: the image as a PNG, in base64. Drawn at twice the
    16 pixels the page shows it at, for screens of high density, as
    upstream's follows the system's icon size. */
QByteArray imagePng(int image)
{
	const QPixmap pixmap = lm::diffImage(static_cast<lm::DiffImage>(image)).pixmap(32, 32);
	QByteArray bytes;
	QBuffer buffer(&bytes);
	buffer.open(QIODevice::WriteOnly);
	pixmap.toImage().save(&buffer, "PNG");
	return bytes.toBase64();
}

void separatedList(const lm::FolderReportData &data, const QString &separator, QString *out)
{
	// GenerateContent: each row after a line break, the ".." row's break
	// written too, though the row is not
	for (const lm::FolderReportData::Row &row : data.rows)
	{
		*out += QLatin1Char('\n');
		if (row.parentFolder)
			continue;
		for (int col = 0; col < row.cells.size(); ++col)
		{
			if (col > 0)
				*out += separator;
			*out += separatedCell(row.cells.at(col), separator);
		}
	}
}

void simpleHtml(const lm::FolderReportData &data, const QString &title, const QString &time,
	QString *out)
{
	*out += QStringLiteral(
		"<!DOCTYPE HTML PUBLIC \"-//W3C//DTD HTML 4.01 Transitional//EN\"\n"
		"\t\"http://www.w3.org/TR/html4/loose.dtd\">\n"
		"<html>\n<head>\n"
		"\t<meta http-equiv=\"Content-Type\" content=\"text/html; charset=UTF-8\">\n"
		"\t<title>");
	*out += entities(title);
	*out += QStringLiteral("</title>\n"
		"\t<style type=\"text/css\">\n\t<!--\n"
		"\t\tbody {\n"
		"\t\t\tfont-family: sans-serif;\n"
		"\t\t\tfont-size: smaller;\n"
		"\t\t}\n"
		"\t\ttable {\n"
		"\t\t\tborder-collapse: collapse;\n"
		"\t\t\tborder: 1px solid gray;\n"
		"\t\t}\n"
		"\t\tth,td {\n"
		"\t\t\tpadding: 3px;\n"
		"\t\t\ttext-align: left;\n"
		"\t\t\tvertical-align: middle;\n"
		"\t\t\tborder: 1px solid gray;\n"
		"\t\t}\n"
		"\t\tth {\n"
		"\t\t\tcolor: white;\n"
		"\t\t\tbackground: blue;\n"
		"\t\t\tpadding: 4px 4px;\n"
		"\t\t\tbackground: linear-gradient(mediumblue, darkblue);\n"
		"\t\t\tposition: sticky; top: 0;\n"
		"\t\t}\n");
	// the images the rows use, the ".." row's among them, and the levels
	std::map<int, bool> usedImages;
	int maxIndent = 0;
	for (const lm::FolderReportData::Row &row : data.rows)
	{
		if (row.image >= 0)
			usedImages[row.image] = true;
		maxIndent = std::max(row.indent, maxIndent);
	}
	for (const auto &[image, used] : usedImages)
		*out += QStringLiteral("\t\t.icon%1 { background-image: url('data:image/png;base64,%2'); "
			"background-repeat: no-repeat; background-size: 16px 16px; }\n")
			.arg(image).arg(QString::fromLatin1(imagePng(image)));
	for (int i = 0; i < maxIndent + 1; ++i)
		*out += QStringLiteral("\t\t.indent%1 { padding-left: %2px; background-position: %3px center; }\n")
			.arg(i).arg(2 * 2 + 16 + 8 * i).arg(2 + 8 * i);
	*out += QStringLiteral("\t-->\n\t</style>\n</head>\n<body>\n");
	// GenerateHTMLHeaderBodyPortion: the title and the time escaped here,
	// which upstream writes as they are (a path may hold < or & here)
	*out += QStringLiteral("<h2>") + entities(title) + QStringLiteral("</h2>\n<p>")
		+ entities(time) + QStringLiteral("</p>\n<table border=\"1\">\n<tr>\n");
	for (const lm::FolderReportData::Column &column : data.columns)
		*out += QStringLiteral("<th>") + entities(column.title) + QStringLiteral("</th>");
	*out += QStringLiteral("</tr>\n");

	for (const lm::FolderReportData::Row &row : data.rows)
	{
		if (row.parentFolder)
			continue;
		// the text's color unless it is black, as upstream leaves it out
		const QString textColor = row.text.isValid() && row.text.rgb() != qRgb(0, 0, 0)
			? QStringLiteral("color: %1; ").arg(hexColor(row.text)) : QString();
		const QColor background = row.background.isValid() ? row.background : QColor(Qt::white);
		*out += QStringLiteral("<tr style='%1background-color: %2'>")
			.arg(textColor, hexColor(background));
		for (int col = 0; col < row.cells.size(); ++col)
		{
			*out += col == 0 ? QStringLiteral("<td class=\"icon%1 indent%2\">")
					.arg(row.image).arg(row.indent)
				: QStringLiteral("<td>");
			if (col == 0 && !row.link.isEmpty())
				*out += QStringLiteral("<a href=\"") + data.linkFolder + QLatin1Char('/')
					+ urlEncoded(row.link) + QStringLiteral("\">") + entities(row.cells.at(col))
					+ QStringLiteral("</a>");
			else
				*out += entities(row.cells.at(col));
			*out += QStringLiteral("</td>");
		}
		*out += QStringLiteral("</tr>\n");
	}
	*out += QStringLiteral("</table>\n</body>\n</html>\n");
}

void simpleXml(const lm::FolderReportData &data, const QString &time, QString *out)
{
	*out += QStringLiteral("<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
		"<WinMergeDiffReport version=\"2\">\n");
	*out += QStringLiteral("<left>") + entities(data.roots.value(0)) + QStringLiteral("</left>\n");
	if (data.roots.size() == 3)
		*out += QStringLiteral("<middle>") + entities(data.roots.at(1)) + QStringLiteral("</middle>\n");
	*out += QStringLiteral("<right>") + entities(data.roots.value(data.roots.size() - 1))
		+ QStringLiteral("</right>\n<time>") + entities(time) + QStringLiteral("</time>\n");
	*out += QStringLiteral("<column_name>");
	for (const lm::FolderReportData::Column &column : data.columns)
		*out += QLatin1Char('<') + column.key + QLatin1Char('>') + entities(column.title)
			+ QStringLiteral("</") + column.key + QLatin1Char('>');
	*out += QStringLiteral("</column_name>\n");
	for (const lm::FolderReportData::Row &row : data.rows)
	{
		if (row.parentFolder)
			continue;
		*out += QStringLiteral("<filediff>");
		for (int col = 0; col < row.cells.size() && col < data.columns.size(); ++col)
		{
			const QString &key = data.columns.at(col).key;
			*out += QLatin1Char('<') + key + QLatin1Char('>') + entities(row.cells.at(col))
				+ QStringLiteral("</") + key + QLatin1Char('>');
		}
		*out += QStringLiteral("</filediff>\n");
	}
	*out += QStringLiteral("</WinMergeDiffReport>\n");
}

} // namespace

namespace lm
{

QString folderReportTitle(const QStringList &roots)
{
	if (roots.size() >= 3)
		return QCoreApplication::translate("FolderReport", "Compare %1 with %2 and %3").arg(roots.at(0), roots.at(1), roots.at(2));
	return QCoreApplication::translate("FolderReport", "Compare %1 with %2").arg(roots.value(0), roots.value(1));
}

QString reportTimeString()
{
	const QDateTime now = QDateTime::currentDateTime();
	QString format = QLocale().timeFormat(QLocale::LongFormat);
	// the time zone left out, as Windows' time format has none
	format.remove(QRegularExpression(QStringLiteral("\\s*t+")));
	return QLocale().toString(now.date(), QLocale::ShortFormat) + QLatin1Char(' ')
		+ QLocale().toString(now.time(), format.trimmed());
}

QByteArray folderReportText(const FolderReportData &data, ReportType type, const QString &time)
{
	const QString title = folderReportTitle(data.roots);
	QString out;
	switch (type)
	{
	case ReportType::CommaList:
	case ReportType::TabList:
	{
		// GenerateHeader: the title, the time and the columns' names, as
		// they are; no line break at the end of the file
		const QString separator = type == ReportType::CommaList
			? QStringLiteral(",") : QStringLiteral("\t");
		out += title + QLatin1Char('\n') + time + QLatin1Char('\n');
		for (int col = 0; col < data.columns.size(); ++col)
		{
			if (col > 0)
				out += separator;
			out += data.columns.at(col).title;
		}
		separatedList(data, separator, &out);
		break;
	}
	case ReportType::SimpleHtml:
		simpleHtml(data, title, time, &out);
		break;
	case ReportType::SimpleXml:
		simpleXml(data, time, &out);
		break;
	}
	return out.toUtf8();
}

QString reportExtension(ReportType type)
{
	switch (type)
	{
	case ReportType::SimpleHtml: return QStringLiteral(".html");
	case ReportType::SimpleXml: return QStringLiteral(".xml");
	case ReportType::CommaList: return QStringLiteral(".csv");
	case ReportType::TabList: return QStringLiteral(".tsv");
	}
	return QStringLiteral(".txt");
}

QString reportFileFilter(ReportType type)
{
	switch (type)
	{
	case ReportType::SimpleHtml:
		return QCoreApplication::translate("FolderReport", "HTML Files (*.htm *.html);;All Files (*)");
	case ReportType::SimpleXml:
		return QCoreApplication::translate("FolderReport", "XML Files (*.xml);;All Files (*)");
	case ReportType::CommaList:
	case ReportType::TabList:
		break;
	}
	return QCoreApplication::translate("FolderReport", "Text Files (*.csv *.asc *.rpt *.txt);;All Files (*)");
}

QString reportTypeName(ReportType type)
{
	switch (type)
	{
	case ReportType::CommaList: return QCoreApplication::translate("FolderReport", "Comma-separated list");
	case ReportType::TabList: return QCoreApplication::translate("FolderReport", "Tab-separated list");
	case ReportType::SimpleHtml: return QCoreApplication::translate("FolderReport", "Simple HTML");
	case ReportType::SimpleXml: return QCoreApplication::translate("FolderReport", "Simple XML");
	}
	return QString();
}

bool writeFolderReport(const FolderReportData &data, ReportType type, const QString &path,
	QString *error)
{
	// paths::CreateIfNeeded, which makes no relative folder
	const QString folder = QFileInfo(path).path();
	if (!QDir::isAbsolutePath(path) || !QDir().mkpath(folder))
	{
		*error = QCoreApplication::translate("FolderReport", "Folder does not exist.");
		return false;
	}
	QFile file(path);
	const QByteArray text = folderReportText(data, type, reportTimeString());
	if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate) || file.write(text) != text.size())
	{
		*error = file.errorString();
		return false;
	}
	return true;
}

bool copyReportToClipboard(const QString &path, bool html)
{
	QFile file(path);
	if (!file.open(QIODevice::ReadOnly))
		return false;
	const QString content = QString::fromUtf8(file.readAll());
	if (content.isEmpty())
		return false;
	auto *data = new QMimeData;
	data->setUrls({ QUrl::fromLocalFile(path) });
	data->setText(content);
	if (html)
		data->setHtml(content);
	QApplication::clipboard()->setMimeData(data);
	return true;
}

} // namespace lm
