// SPDX-License-Identifier: GPL-3.0-or-later
#include "pch.h"

#include "SystemPdfPlugin.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QImageReader>
#include <QLibraryInfo>
#include <QPluginLoader>
#include <QTemporaryDir>

#include <dlfcn.h>
#include <link.h>

namespace lm
{

namespace
{

const char kNetworkSoname[] = "libQt6Network.so.6";

QString &takenPlugin()
{
	static QString plugin;
	return plugin;
}

/** The file a library loaded here came from. */
QString loadedFrom(void *handle)
{
	struct link_map *map = nullptr;
	if (handle == nullptr || dlinfo(handle, RTLD_DI_LINKMAP, &map) != 0 || map == nullptr)
		return {};
	return QFileInfo(QFile::decodeName(map->l_name)).canonicalFilePath();
}

/** The distribution's libQt6Pdf links QtNetwork, and the distribution's
    own QtNetwork would come in with it: built against its own QtCore, it
    calls into QtCore's private API, which changes from one Qt version to
    the next, and brings the distribution's GLib along (through libproxy),
    newer than the one the AppImage carries. The QtNetwork of the Qt
    running here, next to its QtCore, loads first instead, and the loader
    gives it to libQt6Pdf by its name. */
bool loadOwnQtNetwork()
{
	Dl_info core{};
	void *version = dlsym(RTLD_DEFAULT, "qVersion");
	if (version == nullptr || dladdr(version, &core) == 0 || core.dli_fname == nullptr)
		return false;
	const QFileInfo network(QFileInfo(QFile::decodeName(core.dli_fname)).absolutePath()
		+ QLatin1Char('/') + QLatin1String(kNetworkSoname));
	if (!network.isFile())
		return false;
	const QString path = network.canonicalFilePath();
	// a QtNetwork loaded already does only if it is that one
	if (void *loaded = dlopen(kNetworkSoname, RTLD_LAZY | RTLD_NOLOAD))
		return loadedFrom(loaded) == path;
	void *handle = dlopen(QFile::encodeName(path).constData(), RTLD_NOW);
	return handle != nullptr && loadedFrom(handle) == path;
}

/** Where the distribution's plugin is looked for, in this order. */
QStringList candidates()
{
	const QString plugin = QStringLiteral("/qt6/plugins/imageformats/libqpdf.so");
	QStringList candidates;
	// Debian and Ubuntu: the architecture's own folder
#if defined(__x86_64__)
	candidates.append(QStringLiteral("/usr/lib/x86_64-linux-gnu") + plugin);
#elif defined(__aarch64__)
	candidates.append(QStringLiteral("/usr/lib/aarch64-linux-gnu") + plugin);
#endif
	// Fedora and openSUSE, then Arch
	candidates.append(QStringLiteral("/usr/lib64") + plugin);
	candidates.append(QStringLiteral("/usr/lib") + plugin);
	return candidates;
}

} // namespace

void useSystemPdfImagePlugin()
{
	if (QImageReader::supportedImageFormats().contains("pdf"))
		return;
	// the Qt running here has looked in its own plugins already
	const QString ownFormats = QDir(QLibraryInfo::path(QLibraryInfo::PluginsPath)
		+ QStringLiteral("/imageformats")).canonicalPath();
	QString plugin;
	for (const QString &candidate : candidates())
	{
		const QFileInfo info(candidate);
		if (info.isFile() && info.canonicalPath() != ownFormats)
		{
			plugin = info.canonicalFilePath();
			break;
		}
	}
	if (plugin.isEmpty() || !loadOwnQtNetwork())
		return;
	// loaded now, with every symbol of it and of the libraries it brings
	// bound: one this Qt lacks fails here rather than at a PDF's first
	// page, and so does a plugin of a newer Qt
	QPluginLoader loader(plugin);
	loader.setLoadHints(QLibrary::ResolveAllSymbolsHint);
	if (!loader.load())
		return;
	// Qt finds image plugins in the imageformats folder of its plugin
	// paths: one of this run's own, linking to that plugin alone, so that
	// no other plugin of the distribution's Qt comes in
	static QTemporaryDir folder(QDir::tempPath() + QStringLiteral("/libremerge-plugins-XXXXXX"));
	const QString formats = folder.path() + QStringLiteral("/imageformats");
	if (!folder.isValid() || !QDir().mkpath(formats)
		|| !QFile::link(plugin, formats + QStringLiteral("/libqpdf.so")))
		return;
	QCoreApplication::addLibraryPath(folder.path());
	if (QImageReader::supportedImageFormats().contains("pdf"))
		takenPlugin() = plugin;
}

QString systemPdfImagePlugin()
{
	return takenPlugin();
}

} // namespace lm
