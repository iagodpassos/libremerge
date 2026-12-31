// SPDX-License-Identifier: GPL-3.0-or-later
// LibreMerge ports layer: WinMerge's PropertySystem.cpp without the Windows
// Property System (IPropertyStore and the shell's property descriptions).
// What is kept is the part that is WinMerge's own: the hash properties
// Hash.MD5, Hash.SHA1 and Hash.SHA256, which upstream's HashCalc.cpp
// computes with BCrypt and these lines with Poco's digest engines. Any
// other name is not a property here, as on upstream's 32-bit build.
// FunctionNodeProperty.cpp, which reads Windows' PROPVARIANTs, is written
// again at the end for these values.
#ifndef _WIN32

#include "pch.h"
#include "PropertySystem.h"
#include "FilterEngine/FilterExpressionNodes.h"
#include "FilterEngine/FilterExpression.h"
#include "FilterEngine/FilterError.h"
#include "DiffContext.h"
#include "paths.h"
#include "unicoder.h"
#include <Poco/MD5Engine.h>
#include <Poco/SHA1Engine.h>
#include <Poco/SHA2Engine.h>
#include <algorithm>
#include <fstream>
#include <iterator>
#include <sys/stat.h>

namespace
{

struct PROPERTYINFO
{
	const tchar_t *pszCanonicalName;
	const tchar_t *pszDisplayName;
};

// g_HashProperties; a property's key is its place here
const PROPERTYINFO g_HashProperties[] =
{
	{ _T("Hash.MD5"),    _T("MD5") },
	{ _T("Hash.SHA1"),   _T("SHA1") },
	{ _T("Hash.SHA256"), _T("SHA256") },
};

int GetPropertyIndexFromKey(PROPERTYKEY key)
{
	return (key >= 0 && key < static_cast<int>(std::size(g_HashProperties))) ? key : -1;
}

int GetPropertyKeyFromName(const String& canonicalName)
{
	for (size_t i = 0; i < std::size(g_HashProperties); ++i)
	{
		if (canonicalName == g_HashProperties[i].pszCanonicalName)
			return static_cast<int>(i);
	}
	return -1;
}

std::unique_ptr<Poco::DigestEngine> CreateDigestEngine(int index)
{
	switch (index)
	{
	case 0: return std::make_unique<Poco::MD5Engine>();
	case 1: return std::make_unique<Poco::SHA1Engine>();
	default: return std::make_unique<Poco::SHA2Engine>(Poco::SHA2Engine::SHA_256);
	}
}

// CalculateHashValue: the file is read 64 KB at a time. One that cannot be
// opened or read has a hash of no bytes, which is still a hash value; a
// folder is one of them, as CreateFile does not open folders.
bool CalculateHashValue(const String& path, PROPERTYKEY key, PROPVARIANT& value)
{
	const int i = GetPropertyIndexFromKey(key);
	if (i < 0)
		return false;
	value.isHash = true;
	value.hash.clear();
	struct stat st{};
	if (stat(path.c_str(), &st) != 0 || S_ISDIR(st.st_mode))
		return true;
	std::ifstream file(path, std::ios::binary);
	if (!file)
		return true;
	std::unique_ptr<Poco::DigestEngine> engine = CreateDigestEngine(i);
	std::vector<char> buffer(64 * 1024);
	while (file)
	{
		file.read(buffer.data(), static_cast<std::streamsize>(buffer.size()));
		if (file.bad())
			return true;
		const std::streamsize read = file.gcount();
		if (read > 0)
			engine->update(buffer.data(), static_cast<unsigned>(read));
	}
	const Poco::DigestEngine::Digest& digest = engine->digest();
	value.hash.assign(digest.begin(), digest.end());
	return true;
}

// PropVariantCompare for these values: no value first, then the hashes
// byte by byte, a shorter one first when it is the other's start
int CompareValue(const PROPVARIANT& value1, const PROPVARIANT& value2)
{
	if (value1.isHash != value2.isHash)
		return value1.isHash ? 1 : -1;
	if (std::lexicographical_compare(value1.hash.begin(), value1.hash.end(),
			value2.hash.begin(), value2.hash.end()))
		return -1;
	return value1.hash == value2.hash ? 0 : 1;
}

String FormatHash(const std::vector<uint8_t>& hash)
{
	String value;
	for (const uint8_t c : hash)
	{
		value += "0123456789abcdef"[c >> 4];
		value += "0123456789abcdef"[c & 0xf];
	}
	return value;
}

} // namespace

PropertyValues::PropertyValues() = default;
PropertyValues::~PropertyValues() = default;

int PropertyValues::CompareValues(const PropertyValues& values1, const PropertyValues& values2, unsigned index)
{
	if (index >= values1.m_values.size())
		return -1;
	if (index >= values2.m_values.size())
		return 1;
	return CompareValue(values1.m_values[index], values2.m_values[index]);
}

// no property here is a number
int64_t PropertyValues::DiffValues(const PropertyValues& values1, const PropertyValues& values2, unsigned index, bool& numeric)
{
	numeric = false;
	if (index >= values1.m_values.size())
		return -1;
	if (index >= values2.m_values.size())
		return 1;
	return CompareValue(values1.m_values[index], values2.m_values[index]);
}

int PropertyValues::CompareAllValues(const PropertyValues& values1, const PropertyValues& values2)
{
	if (values1.m_values.size() < values2.m_values.size())
		return -1;
	if (values1.m_values.size() > values2.m_values.size())
		return 1;
	for (size_t i = 0; i < values1.m_values.size(); ++i)
	{
		const int result = CompareValue(values1.m_values[i], values2.m_values[i]);
		if (result != 0)
			return result;
	}
	return 0;
}

bool PropertyValues::IsEmptyValue(size_t index) const
{
	return (index < m_values.size() && !m_values[index].isHash);
}

bool PropertyValues::IsHashValue(size_t index) const
{
	return (index < m_values.size() && m_values[index].isHash);
}

std::vector<uint8_t> PropertyValues::GetHashValue(size_t index) const
{
	if (index >= m_values.size() || !m_values[index].isHash)
		return {};
	return m_values[index].hash;
}

// upstream enumerates the system's properties, then adds the hash ones
PropertySystem::PropertySystem(ENUMFILTER filter)
{
	(void)filter;
	std::vector<String> hashPropertyNames;
	for (const auto& info : g_HashProperties)
		hashPropertyNames.push_back(info.pszCanonicalName);
	AddProperties(hashPropertyNames);
}

PropertySystem::PropertySystem(const std::vector<String>& canonicalNames)
{
	AddProperties(canonicalNames);
}

bool PropertySystem::AddProperty(const String& name)
{
	const int key = GetPropertyKeyFromName(name);
	if (key < 0)
		return false;
	m_keys.push_back(key);
	m_canonicalNames.push_back(name);
	return true;
}

void PropertySystem::AddProperties(const std::vector<String>& canonicalNames)
{
	for (const auto& name : canonicalNames)
		AddProperty(name);
}

// false, as upstream's when only hash properties were asked for
bool PropertySystem::GetPropertyValues(const String& path, PropertyValues& values)
{
	values.m_values.clear();
	for (const auto& key : m_keys)
	{
		PROPVARIANT value2{};
		CalculateHashValue(path, key, value2);
		values.m_values.push_back(value2);
	}
	return false;
}

int PropertySystem::GetPropertyIndex(const String& canonicalName)
{
	auto it = std::find(m_canonicalNames.begin(), m_canonicalNames.end(), canonicalName);
	if (it != m_canonicalNames.end())
		return static_cast<int>(std::distance(m_canonicalNames.begin(), it));
	return -1;
}

// the hash properties have no description in the shell to give a type
bool PropertySystem::GetPropertyType(unsigned index, VARTYPE& vt) const
{
	(void)index;
	vt = 0;
	return false;
}

String PropertySystem::FormatPropertyValue(const PropertyValues& values, unsigned index)
{
	if (index >= values.m_values.size() || !values.m_values[index].isHash)
		return _T("");
	return FormatHash(values.m_values[index].hash);
}

bool PropertySystem::GetDisplayNames(std::vector<String>& names)
{
	for (const auto& key : m_keys)
	{
		const int i = GetPropertyIndexFromKey(key);
		if (i >= 0)
			names.push_back(g_HashProperties[i].pszDisplayName);
	}
	return true;
}

bool PropertySystem::HasHashProperties() const
{
	for (const auto& key : m_keys)
	{
		if (GetPropertyIndexFromKey(key) >= 0)
			return true;
	}
	return false;
}

// --- FunctionNodeProperty.cpp ---

// ConvertPROPVARIANTToValueType: a hash is its bytes in lowercase hex
static ValueType ConvertPROPVARIANTToValueType(const PROPVARIANT& propvalue)
{
	if (!propvalue.isHash)
		return std::monostate{};
	return ucr::toUTF8(FormatHash(propvalue.hash));
}

static auto prop(int index, const String& name, const FilterEvalContext& ectxt) -> ValueType
{
	if (!ectxt.di->diffcode.exists(index))
		return std::monostate{};
	// LibreMerge: a comparison with no property system gives no value
	// (upstream dereferences it: a file comparison's line filter has none)
	if (ectxt.expr->ctxt == nullptr || !ectxt.expr->ctxt->m_pPropertySystem)
		return std::monostate{};
	auto& properties = const_cast<DIFFITEM&>(*ectxt.di).diffFileInfo[index].m_pAdditionalProperties;
	if (!ectxt.di->diffFileInfo[index].m_pAdditionalProperties)
	{
		properties.reset(new PropertyValues());
		if (ectxt.di->diffcode.exists(index))
		{
			const String relpath = paths::ConcatPath(ectxt.di->diffFileInfo[index].path, ectxt.di->diffFileInfo[index].filename);
			const String path = paths::ConcatPath(ectxt.expr->ctxt->GetPath(index), relpath);
			ectxt.expr->ctxt->m_pPropertySystem->GetPropertyValues(path, *properties);
		}
		else
		{
			size_t numprops = ectxt.expr->ctxt->m_pPropertySystem->GetCanonicalNames().size();
			properties->Resize(numprops);
		}
	}
	const int propindex = ectxt.expr->ctxt->m_pPropertySystem->GetPropertyIndex(name);
	if (propindex < 0)
		return std::monostate{};
	return ConvertPROPVARIANTToValueType((*properties)[propindex]);
}

static auto propary(const String& name, const FilterEvalContext& ectxt) -> ValueType
{
	std::shared_ptr<std::vector<ValueType2>> values = std::make_shared<std::vector<ValueType2>>();
	const int dirs = ectxt.expr->ctxt->GetCompareDirs();
	for (int i = 0; i < dirs; ++i)
		values->emplace_back(ValueType2{ prop(i, name, ectxt) });
	return values;
}

void FunctionNode::SetPropFunc(int side, int prefixlen, bool singlePane)
{
	if (!args || args->size() != 1)
		throw InvalidArgumentCountError(functionName + " function requires 1 argument");
	auto strLit = dynamic_cast<StringLiteral*>((*args)[0]);
	if (!strLit)
		throw InvalidArgumentError(functionName + " function requires a string literal as argument");
	String propName = ucr::toTString(strLit->value);
	PropertySystem propSys({ propName });
	const int propindex = propSys.GetPropertyIndex(propName);
	if (propindex < 0)
		throw InvalidPropertyNameError(strLit->value);
	if (prefixlen == 0 && !singlePane)
		func = [propName](const FilterEvalContext& ectxt, std::vector<ExprNode*>*) -> ValueType
			{ return propary(propName, ectxt); };
	else
		func = [propName, side](const FilterEvalContext& ectxt, std::vector<ExprNode*>*) -> ValueType
			{ return prop((side < 0) ? (ectxt.expr->ctxt->GetCompareDirs() - 1) : side, propName, ectxt); };
}

#endif // !_WIN32
