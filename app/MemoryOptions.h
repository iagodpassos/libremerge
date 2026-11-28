// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <algorithm>
#include <map>
#include <vector>
#include <QString>

#include "OptionsMgr.h"
#include "UnicodeString.h"

namespace lm
{

/**
 * Options kept in memory only, which notes the ones saved into it, in the
 * order they were: what is written to or read from a file of options
 * apart from the application's own (upstream's CIniOptionsMgr on a file).
 */
class MemoryOptions : public COptionsMgr
{
public:
	using COptionsMgr::InitOption;
	using COptionsMgr::SaveOption;

	int InitOption(const String &name, const varprop::VariantValue &defaultValue) override
	{
		return AddOption(name, defaultValue);
	}
	int InitOption(const String &name, const String &defaultValue) override
	{
		varprop::VariantValue value;
		value.SetString(defaultValue);
		return AddOption(name, value);
	}
	int InitOption(const String &name, const tchar_t *defaultValue) override
	{
		return InitOption(name, String(defaultValue));
	}
	int InitOption(const String &name, int defaultValue, bool = true) override
	{
		varprop::VariantValue value;
		value.SetInt(defaultValue);
		return AddOption(name, value);
	}
	int InitOption(const String &name, bool defaultValue) override
	{
		varprop::VariantValue value;
		value.SetBool(defaultValue);
		return AddOption(name, value);
	}
	int SaveOption(const String &name) override
	{
		if (std::find(m_saved.begin(), m_saved.end(), name) == m_saved.end())
			m_saved.push_back(name);
		return COption::OPT_OK;
	}
	int SaveOption(const String &name, const varprop::VariantValue &value) override
	{
		const int result = Set(name, value);
		return result == COption::OPT_OK ? SaveOption(name) : result;
	}
	int SaveOption(const String &name, const String &value) override
	{
		varprop::VariantValue variant;
		variant.SetString(value);
		return SaveOption(name, variant);
	}
	int SaveOption(const String &name, const tchar_t *value) override
	{
		return SaveOption(name, String(value));
	}
	int SaveOption(const String &name, int value) override
	{
		varprop::VariantValue variant;
		variant.SetInt(value);
		return SaveOption(name, variant);
	}
	int SaveOption(const String &name, bool value) override
	{
		varprop::VariantValue variant;
		variant.SetBool(value);
		return SaveOption(name, variant);
	}
	int FlushOptions() override { return COption::OPT_OK; }
	std::map<String, String> ReadStoredSection(const String &) override { return {}; }
	void SetSerializing(bool = true) override {}

	/** The options saved, in order (an import saves the ones its file
	    has). */
	const std::vector<String> &saved() const { return m_saved; }

	/** The "[WinMerge]" values of a file of options (ReadIniFile). */
	static std::map<String, String> read(const QString &path)
	{
		return ReadIniFile(path.toStdString(), _T("WinMerge"));
	}

private:
	std::vector<String> m_saved;
};

} // namespace lm
