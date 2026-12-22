// SPDX-License-Identifier: GPL-3.0-or-later
#include "FindText.h"

#include <algorithm>
#include <utility>
#include <vector>
#include <QHash>
#include <QRegularExpression>
#include <QSettings>
#include <QSignalBlocker>

#include "SyntaxColors.h"

namespace
{

/** xisalnum: a letter or digit, "_", or any character past ASCII. */
bool isWordChar(QChar c)
{
	const ushort u = c.unicode();
	if (u > 0x7f || u == '_')
		return true;
	return (u >= '0' && u <= '9') || (u >= 'a' && u <= 'z') || (u >= 'A' && u <= 'Z');
}

/** Upstream compiles the expression at every search; the last few are
    kept here instead. */
const QRegularExpression &compiled(const QString &pattern, bool matchCase)
{
	static QHash<QString, QRegularExpression> cache;
	const QString key = (matchCase ? QLatin1Char('1') : QLatin1Char('0')) + pattern;
	auto it = cache.constFind(key);
	if (it != cache.constEnd())
		return it.value();
	if (cache.size() >= 16)
		cache.clear();
	return cache.insert(key, QRegularExpression(pattern, matchCase
		? QRegularExpression::NoPatternOption
		: QRegularExpression::CaseInsensitiveOption)).value();
}

const QString kSection = QStringLiteral("Editor/");
constexpr int kRememberCount = 64;

struct History
{
	QHash<QString, QStringList> groups;
	bool loaded = false;
};

History &history()
{
	static History store;
	if (!store.loaded)
	{
		store.loaded = true;
		QSettings settings;
		for (const QString &group : { QStringLiteral("FindText"), QStringLiteral("ReplaceText") })
		{
			const QStringList items = settings.value(kSection + group).toStringList();
			if (!items.isEmpty())
				store.groups.insert(group, items);
		}
	}
	return store;
}

} // namespace

namespace lm
{

unsigned searchInfosToFlags(const LastSearchInfos &infos)
{
	unsigned flags = 0;
	if (infos.matchCase)
		flags |= FindMatchCase;
	if (infos.wholeWord)
		flags |= FindWholeWord;
	if (infos.regExp)
		flags |= FindRegExp;
	if (infos.direction == 0)
		flags |= FindDirectionUp;
	if (infos.noWrap)
		flags |= FindNoWrap;
	if (infos.noClose)
		flags |= FindNoClose;
	return flags;
}

void flagsToSearchInfos(LastSearchInfos *infos, unsigned flags)
{
	infos->matchCase = (flags & FindMatchCase) != 0;
	infos->wholeWord = (flags & FindWholeWord) != 0;
	infos->regExp = (flags & FindRegExp) != 0;
	infos->direction = (flags & FindDirectionUp) == 0 ? 1 : 0;
	infos->noWrap = (flags & FindNoWrap) != 0;
	infos->noClose = (flags & FindNoClose) != 0;
}

int findStringHelper(const QString &line, int from, const QString &what,
	unsigned flags, int *length, QRegularExpressionMatch *match, int end)
{
	const int limit = end < 0 ? line.size() : qMin(end, static_cast<int>(line.size()));
	from = qBound(0, from, limit);
	if (flags & FindRegExp)
	{
		// an expression that starts with "^" matches at the line's start only
		if (what.startsWith(QLatin1Char('^')) && from != 0)
			return -1;
		const QRegularExpression &expression = compiled(what, (flags & FindMatchCase) != 0);
		if (!expression.isValid())
			return -1;
		const QString subject = limit < line.size() ? line.left(limit) : line;
		const QRegularExpressionMatch found = expression.match(subject, from);
		if (!found.hasMatch())
			return -1;
		int pos = static_cast<int>(found.capturedStart(0));
		int len = static_cast<int>(found.capturedLength(0));
		// a match that starts on the LF of a CR LF takes the CR in
		if (pos >= 1 && pos < subject.size() && subject.at(pos) == QLatin1Char('\n')
			&& subject.at(pos - 1) == QLatin1Char('\r'))
		{
			--pos;
			++len;
		}
		*length = len;
		if (match != nullptr)
			*match = found;
		return pos;
	}

	const int n = static_cast<int>(what.size());
	*length = n;
	if (n == 0)
		return -1;
	const Qt::CaseSensitivity cs = (flags & FindMatchCase) ? Qt::CaseSensitive
		: Qt::CaseInsensitive;
	const QStringView searched = QStringView(line).left(limit);
	for (int start = from;;)
	{
		const int pos = static_cast<int>(searched.indexOf(what, start, cs));
		if (pos < 0)
			return -1;
		if ((flags & FindWholeWord) == 0)
			return pos;
		if ((pos > 0 && isWordChar(line.at(pos - 1)))
			|| (pos + n < line.size() && isWordChar(line.at(pos + n))))
		{
			start = pos + 1;
			continue;
		}
		return pos;
	}
}

int howManyEols(QStringView text)
{
	int count = 0;
	bool wasCr = false;
	for (const QChar c : text)
	{
		if (c == QLatin1Char('\n'))
		{
			if (wasCr)
				wasCr = false;
			else
				++count;
		}
		else if (c == QLatin1Char('\r'))
		{
			++count;
			wasCr = true;
		}
		else
			wasCr = false;
	}
	return count;
}

bool rxReplace(const QString &replacement, const QRegularExpressionMatch &match,
	QString *result)
{
	enum { UpCase = 1, DownCase = 2, UpNext = 4, DownNext = 8 };
	QString dest;
	int flag = 0;
	const auto add = [&dest, &flag](QString piece) {
		if (piece.isEmpty())
			return;
		if (flag & UpCase)
		{
			for (QChar &c : piece)
				c = c.toUpper();
		}
		else if (flag & DownCase)
		{
			for (QChar &c : piece)
				c = c.toLower();
		}
		if (flag & UpNext)
		{
			piece[0] = piece.at(0).toUpper();
			flag &= ~UpNext;
		}
		else if (flag & DownNext)
		{
			piece[0] = piece.at(0).toLower();
			flag &= ~DownNext;
		}
		dest += piece;
	};
	// \xHH, \dDDD, \oOOO: a character by the digits that follow
	const auto code = [&replacement](int *at, int digits, int base, int *value) {
		*value = 0;
		for (int k = 0; k < digits; ++k)
		{
			if (*at >= replacement.size())
				return false;
			const int digit = QString(replacement.at(*at)).toInt(nullptr, 16);
			const QChar c = replacement.at(*at).toUpper();
			const bool hex = (c >= QLatin1Char('0') && c <= QLatin1Char('9'))
				|| (c >= QLatin1Char('A') && c <= QLatin1Char('F'));
			if (!hex || digit >= base)
				return false;
			*value = *value * base + digit;
			++*at;
		}
		return true;
	};

	int i = 0;
	while (i < replacement.size())
	{
		const QChar ch = replacement.at(i++);
		if (ch != QLatin1Char('\\'))
		{
			add(QString(ch));
			continue;
		}
		if (i >= replacement.size())
			return false; // a "\" with nothing after it
		const QChar escaped = replacement.at(i++);
		const ushort e = escaped.unicode();
		if (e >= '0' && e <= '9')
		{
			const int group = e - '0';
			if (match.capturedStart(group) < 0)
				return false;
			add(match.captured(group));
			continue;
		}
		int value = 0;
		switch (e)
		{
		case 'r': add(QStringLiteral("\r")); break;
		case 'n': add(QStringLiteral("\n")); break;
		case 'b': add(QString(QChar(0x08))); break;
		case 'a': add(QString(QChar(0x07))); break;
		case 't': add(QStringLiteral("\t")); break;
		case 'U': flag |= UpCase; break;
		case 'u': flag |= UpNext; break;
		case 'L': flag |= DownCase; break;
		case 'l': flag |= DownNext; break;
		case 'E':
		case 'e': flag &= ~(UpCase | DownCase); break;
		case 'x':
		case 'd':
		case 'o':
			if (!code(&i, e == 'x' ? 2 : 3, e == 'x' ? 16 : e == 'd' ? 10 : 8, &value))
			{
				result->clear();
				return true;
			}
			add(QString(QChar(static_cast<ushort>(value))));
			break;
		default:
			add(QString(escaped));
			break;
		}
	}
	*result = dest;
	return true;
}

QStringList searchHistory(const QString &group)
{
	return history().groups.value(group);
}

void fillSearchHistory(const QString &group, const QString &text)
{
	if (text.isEmpty())
		return;
	QStringList &items = history().groups[group];
	// FindStringExact, which leaves case aside
	for (int i = 0; i < items.size(); ++i)
	{
		if (items.at(i).compare(text, Qt::CaseInsensitive) == 0)
		{
			items.removeAt(i);
			break;
		}
	}
	items.prepend(text);
	while (items.size() > kRememberCount)
		items.removeLast();
}

void saveSearchHistory()
{
	QSettings settings;
	const History &store = history();
	for (auto it = store.groups.cbegin(); it != store.groups.cend(); ++it)
		settings.setValue(kSection + it.key(), it.value());
}

void resetSearchHistoryForTest()
{
	History &store = history();
	store.groups.clear();
	QSettings settings;
	settings.remove(kSection + QStringLiteral("FindText"));
	settings.remove(kSection + QStringLiteral("ReplaceText"));
}

TextMarkers::TextMarkers()
{
	load();
}

TextMarkers *TextMarkers::instance()
{
	static TextMarkers *markers = new TextMarkers;
	return markers;
}

QString TextMarkers::searchKey()
{
	return QStringLiteral("EDITOR_MARKER");
}

QString TextMarkers::autoSelectionKey()
{
	return QStringLiteral("AUTO_SELECTION");
}

QString TextMarkers::markAllKey(int color)
{
	return QStringLiteral("FIND_MARK%1").arg(COLORINDEX_MARKERBKGND0 + color);
}

QString TextMarkers::makeNewId(const Map &markers)
{
	// the number after "MARKER" (what follows "EDITOR" reads as none)
	int last = 0;
	for (const auto &entry : markers)
	{
		if (entry.first.size() > 6)
			last = qMax(last, entry.first.mid(6).trimmed().toInt());
	}
	return QStringLiteral("MARKER%1").arg(last + 1, 4);
}

void TextMarkers::setMarker(const QString &key, const QString &findWhat, unsigned flags,
	int color, bool userDefined, bool visible)
{
	Marker marker;
	marker.findWhat = findWhat;
	marker.flags = flags;
	marker.color = color;
	marker.userDefined = userDefined;
	marker.visible = visible;
	const auto it = m_markers.find(key);
	const bool same = it != m_markers.end() && it->second.findWhat == findWhat
		&& it->second.flags == flags && it->second.color == color
		&& it->second.userDefined == userDefined && it->second.visible == visible;
	if (same)
		return;
	m_markers.insert_or_assign(key, marker);
	if (m_enabled)
		emit changed();
}

void TextMarkers::deleteMarker(const QString &key)
{
	if (m_markers.erase(key) > 0)
		emit changed();
}

void TextMarkers::deleteMarkers(const QString &prefix)
{
	bool deleted = false;
	for (auto it = m_markers.begin(); it != m_markers.end();)
	{
		if (it->first.startsWith(prefix))
		{
			it = m_markers.erase(it);
			deleted = true;
		}
		else
			++it;
	}
	if (deleted)
		emit changed();
}

void TextMarkers::markAll(int color, const QString &findWhat, unsigned flags)
{
	setMarker(markAllKey(color), findWhat, flags, color, false);
}

void TextMarkers::clearAllHighlights()
{
	{
		const QSignalBlocker quiet(this);
		deleteMarker(searchKey());
		deleteMarker(autoSelectionKey());
		deleteMarkers(QStringLiteral("FIND_MARK"));
	}
	// UpdateViews, whether or not any went
	emit changed();
}

void TextMarkers::setMarkers(const Map &markers, bool enabled)
{
	m_markers = markers;
	m_enabled = enabled;
	emit changed();
}

QList<TextMarkers::Stretch> TextMarkers::stretches(const QString &line) const
{
	QList<Stretch> found;
	if (!m_enabled)
		return found;
	for (const auto &entry : m_markers)
	{
		const Marker &marker = entry.second;
		if (!marker.visible || marker.findWhat.isEmpty())
			continue;
		for (int at = 0; at < line.size();)
		{
			int length = 0;
			const int pos = findStringHelper(line, at, marker.findWhat,
				marker.flags | FindNoWrap, &length);
			if (pos < 0)
				break;
			const int shown = qMin(length, static_cast<int>(line.size()) - pos);
			if (shown > 0)
				found.append({ pos, shown, marker.color });
			at = pos + (length == 0 ? 1 : length);
		}
	}
	return found;
}

QList<TextMarkers::Stretch> TextMarkers::stretches(int line, int lineCount,
	const std::function<QString(int)> &lineText, const std::function<QString(int)> &lineEol) const
{
	QList<Stretch> found;
	if (!m_enabled)
		return found;
	const QString text = lineText(line);
	const int length = static_cast<int>(text.size());
	for (const auto &entry : m_markers)
	{
		const Marker &marker = entry.second;
		if (!marker.visible || marker.findWhat.isEmpty())
			continue;
		// the line breaks of the expression, CR LF as one
		QString pattern = marker.findWhat;
		if (marker.flags & FindRegExp)
		{
			pattern.replace(QStringLiteral("\\r"), QStringLiteral("\r"));
			pattern.replace(QStringLiteral("\\n"), QStringLiteral("\n"));
		}
		int newlineCount = 0;
		bool afterCR = false;
		for (const QChar ch : pattern)
		{
			if (ch == QLatin1Char('\r'))
			{
				++newlineCount;
				afterCR = true;
			}
			else if (ch == QLatin1Char('\n'))
			{
				if (!afterCR)
					++newlineCount;
				afterCR = false;
			}
			else
				afterCR = false;
		}
		if (!(marker.flags & FindRegExp) || newlineCount == 0)
		{
			// the per-line matcher
			for (int at = 0; at < length;)
			{
				int matched = 0;
				const int pos = findStringHelper(text, at, marker.findWhat,
					marker.flags | FindNoWrap, &matched);
				if (pos < 0)
					break;
				const int shown = qMin(matched, length - pos);
				if (shown > 0)
					found.append({ pos, shown, marker.color });
				at = pos + (matched == 0 ? 1 : matched);
			}
			continue;
		}
		// a match that starts on an earlier line can still cover this one
		std::vector<std::pair<int, int>> ranges;
		for (int startLine = qMax(0, line - newlineCount); startLine <= line; ++startLine)
		{
			QString window;
			int targetStart = 0;
			int targetEnd = 0;
			int startLineEnd = 0;
			const int endLine = qMin(lineCount - 1, startLine + newlineCount);
			for (int l = startLine; l <= endLine; ++l)
			{
				// each line's own break, as the search finds them
				if (l != startLine)
					window += lineEol(l - 1);
				if (l == startLine + 1)
					startLineEnd = static_cast<int>(window.size());
				if (l == line)
					targetStart = static_cast<int>(window.size());
				window += lineText(l);
				if (l == line)
					targetEnd = static_cast<int>(window.size());
			}
			if (startLine == endLine)
				startLineEnd = static_cast<int>(window.size());
			for (int searchPos = 0; searchPos < window.size();)
			{
				int matched = 0;
				const int pos = findStringHelper(window, searchPos, marker.findWhat,
					marker.flags | FindNoWrap, &matched);
				if (pos < 0)
					break;
				// a match that begins on a later line is that line's
				if (pos < startLineEnd)
				{
					const int begin = qMax(pos, targetStart);
					const int end = qMin(pos + matched, targetEnd);
					if (begin < end)
						ranges.emplace_back(begin - targetStart, end - targetStart);
				}
				searchPos = pos + qMax(matched, 1);
			}
		}
		// the ranges in order, those that overlap joined
		std::sort(ranges.begin(), ranges.end());
		QList<Stretch> joined;
		for (const auto &range : ranges)
		{
			if (range.first < 0 || range.second > length)
				continue;
			if (!joined.isEmpty() && range.first <= joined.last().start + joined.last().length)
			{
				Stretch &last = joined.last();
				last.length = qMax(last.start + last.length, range.second) - last.start;
				continue;
			}
			joined.append({ range.first, range.second - range.first, marker.color });
		}
		found += joined;
	}
	return found;
}

/** Upstream writes them in one text, which reads every marker back as
    shown; here each keeps whether it shows. */
void TextMarkers::save() const
{
	QSettings settings;
	settings.setValue(kSection + QStringLiteral("MarkersEnabled"), m_enabled);
	settings.remove(kSection + QStringLiteral("Markers"));
	settings.beginWriteArray(kSection + QStringLiteral("Markers"));
	int index = 0;
	for (const auto &entry : m_markers)
	{
		if (!entry.second.userDefined)
			continue;
		settings.setArrayIndex(index++);
		settings.setValue(QStringLiteral("Key"), entry.first);
		settings.setValue(QStringLiteral("FindWhat"), entry.second.findWhat);
		settings.setValue(QStringLiteral("Flags"), entry.second.flags);
		settings.setValue(QStringLiteral("Color"), entry.second.color);
		settings.setValue(QStringLiteral("Visible"), entry.second.visible);
	}
	settings.endArray();
}

void TextMarkers::load()
{
	for (auto it = m_markers.begin(); it != m_markers.end();)
		it = it->second.userDefined ? m_markers.erase(it) : std::next(it);
	QSettings settings;
	m_enabled = settings.value(kSection + QStringLiteral("MarkersEnabled"), true).toBool();
	const int count = settings.beginReadArray(kSection + QStringLiteral("Markers"));
	for (int i = 0; i < count; ++i)
	{
		settings.setArrayIndex(i);
		Marker marker;
		marker.findWhat = settings.value(QStringLiteral("FindWhat")).toString();
		marker.flags = settings.value(QStringLiteral("Flags")).toUInt();
		marker.color = qBound(static_cast<int>(MarkerColor1),
			settings.value(QStringLiteral("Color"), static_cast<int>(MarkerColor1)).toInt(),
			static_cast<int>(MarkerColor3));
		marker.userDefined = true;
		marker.visible = settings.value(QStringLiteral("Visible"), true).toBool();
		const QString key = settings.value(QStringLiteral("Key")).toString();
		if (!key.isEmpty())
			m_markers.insert_or_assign(key, marker);
	}
	settings.endArray();
	emit changed();
}

} // namespace lm
