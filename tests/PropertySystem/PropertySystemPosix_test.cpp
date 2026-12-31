// SPDX-License-Identifier: GPL-3.0-or-later
// LibreMerge: the hash properties of the POSIX property system
// (engine/ports/property_system_posix.cpp), which upstream has no test of:
// the names it knows, the hashes of a file, of one it cannot read and of a
// folder, and prop() in a filter expression, with and without a property
// system in the comparison.
#include "pch.h"
#include <gtest/gtest.h>
#include <fstream>
#include <string>
#include <vector>
#include <unistd.h>
#include <sys/stat.h>
#include "PropertySystem.h"
#include "FilterEngine/FilterExpression.h"
#include "FilterEngine/FilterError.h"
#include "DiffContext.h"
#include "DiffItem.h"
#include "PathContext.h"

namespace
{

	// the digests of "abc" (RFC 1321, FIPS 180)
	const char kMd5Abc[] = "900150983cd24fb0d6963f7d28e17f72";
	const char kSha1Abc[] = "a9993e364706816aba3e25717850c26c9cd0d89d";
	const char kSha256Abc[] = "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad";

	class PropertySystemPosixTest : public ::testing::Test
	{
	protected:
		void SetUp() override
		{
			char pattern[] = "/tmp/lm-propsys-XXXXXX";
			ASSERT_NE(nullptr, mkdtemp(pattern));
			m_root = pattern;
			for (const char *side : { "/left", "/right" })
				ASSERT_EQ(0, mkdir((m_root + side).c_str(), 0700));
			write("/left/a.txt", "abc");
			write("/right/a.txt", "abc");
			write("/left/b.txt", "abc");
			write("/right/b.txt", "abd");
			ASSERT_EQ(0, mkdir((m_root + "/left/sub").c_str(), 0700));
		}

		void TearDown() override
		{
			for (const char *file : { "/left/a.txt", "/right/a.txt", "/left/b.txt", "/right/b.txt" })
				unlink((m_root + file).c_str());
			for (const char *folder : { "/left/sub", "/left", "/right", "" })
				rmdir((m_root + folder).c_str());
		}

		void write(const std::string& relpath, const std::string& text)
		{
			std::ofstream out(m_root + relpath, std::ios::binary);
			out << text;
		}

		static void setItem(DIFFITEM& di, const char *name)
		{
			for (int i = 0; i < 2; ++i)
			{
				di.diffFileInfo[i].path = "";
				di.diffFileInfo[i].filename = name;
				di.diffcode.setSideFlag(i);
			}
		}

		std::string m_root;
	};

	TEST_F(PropertySystemPosixTest, KnowsOnlyTheHashProperties)
	{
		PropertySystem props({ _T("Hash.MD5"), _T("System.Size"), _T("Hash.SHA256") });
		const std::vector<String> expected = { _T("Hash.MD5"), _T("Hash.SHA256") };
		EXPECT_EQ(expected, props.GetCanonicalNames());
		EXPECT_EQ(0, props.GetPropertyIndex(_T("Hash.MD5")));
		EXPECT_EQ(1, props.GetPropertyIndex(_T("Hash.SHA256")));
		EXPECT_EQ(-1, props.GetPropertyIndex(_T("Hash.SHA1")));
		EXPECT_EQ(-1, props.GetPropertyIndex(_T("System.Size")));
		EXPECT_TRUE(props.HasHashProperties());
		std::vector<String> names;
		EXPECT_TRUE(props.GetDisplayNames(names));
		EXPECT_EQ((std::vector<String>{ _T("MD5"), _T("SHA256") }), names);

		EXPECT_FALSE(PropertySystem(std::vector<String>{}).HasHashProperties());
		EXPECT_FALSE(PropertySystem({ _T("System.Size") }).HasHashProperties());

		// the system's properties, then the hash ones: here only the latter
		PropertySystem all(PropertySystem::ALL);
		EXPECT_EQ((std::vector<String>{ _T("Hash.MD5"), _T("Hash.SHA1"), _T("Hash.SHA256") }),
			all.GetCanonicalNames());
	}

	TEST_F(PropertySystemPosixTest, HashesOfAFile)
	{
		PropertySystem props({ _T("Hash.MD5"), _T("Hash.SHA1"), _T("Hash.SHA256") });
		PropertyValues values;
		props.GetPropertyValues(m_root + "/left/a.txt", values);
		ASSERT_EQ(3u, values.GetSize());
		for (size_t i = 0; i < 3; ++i)
		{
			EXPECT_TRUE(values.IsHashValue(i));
			EXPECT_FALSE(values.IsEmptyValue(i));
		}
		EXPECT_EQ(kMd5Abc, props.FormatPropertyValue(values, 0));
		EXPECT_EQ(kSha1Abc, props.FormatPropertyValue(values, 1));
		EXPECT_EQ(kSha256Abc, props.FormatPropertyValue(values, 2));
		EXPECT_EQ(16u, values.GetHashValue(0).size());
		EXPECT_EQ(_T(""), props.FormatPropertyValue(values, 3));

		// the same content, the same values; another, other ones
		PropertyValues same, other;
		props.GetPropertyValues(m_root + "/right/a.txt", same);
		props.GetPropertyValues(m_root + "/right/b.txt", other);
		EXPECT_EQ(0, PropertyValues::CompareAllValues(values, same));
		EXPECT_NE(0, PropertyValues::CompareAllValues(values, other));
		EXPECT_EQ(0, PropertyValues::CompareValues(values, same, 0));
		bool numeric = true;
		EXPECT_NE(0, PropertyValues::DiffValues(values, other, 0, numeric));
		EXPECT_FALSE(numeric);
	}

	TEST_F(PropertySystemPosixTest, NoBytesForWhatCannotBeRead)
	{
		PropertySystem props({ _T("Hash.MD5") });
		for (const char *path : { "/left/missing.txt", "/left/sub" })
		{
			PropertyValues values;
			props.GetPropertyValues(m_root + path, values);
			ASSERT_EQ(1u, values.GetSize());
			EXPECT_TRUE(values.IsHashValue(0)) << path;
			EXPECT_TRUE(values.GetHashValue(0).empty()) << path;
			EXPECT_EQ(_T(""), props.FormatPropertyValue(values, 0)) << path;
		}
		// a value never read is none
		PropertyValues unread;
		unread.Resize(1);
		EXPECT_TRUE(unread.IsEmptyValue(0));
		EXPECT_FALSE(unread.IsHashValue(0));
		PropertyValues read;
		props.GetPropertyValues(m_root + "/left/a.txt", read);
		EXPECT_LT(PropertyValues::CompareValues(unread, read, 0), 0);
	}

	TEST_F(PropertySystemPosixTest, PropInFilterExpressions)
	{
		PathContext paths(m_root + "/left", m_root + "/right");
		CDiffContext ctxt(paths, 0);
		ctxt.m_pPropertySystem.reset(new PropertySystem({ _T("Hash.MD5") }));
		DIFFITEM same, other;
		setItem(same, "a.txt");
		setItem(other, "b.txt");

		FilterExpression fe;
		fe.SetDiffContext(&ctxt);
		EXPECT_TRUE(fe.Parse("allequal(prop(\"Hash.MD5\"))"));
		EXPECT_TRUE(fe.Evaluate(same));
		EXPECT_FALSE(fe.Evaluate(other));
		EXPECT_TRUE(fe.Parse(std::string("LeftProp(\"Hash.MD5\") == \"") + kMd5Abc + "\""));
		EXPECT_TRUE(fe.Evaluate(other));
		EXPECT_TRUE(fe.Parse(std::string("RightProp(\"Hash.MD5\") == \"") + kMd5Abc + "\""));
		EXPECT_FALSE(fe.Evaluate(other));
		const std::vector<std::string> names = fe.GetPropertyNames();
		EXPECT_EQ((std::vector<std::string>{ "Hash.MD5" }), names);

		// a name that is not a property is an error, as before
		EXPECT_FALSE(fe.Parse("prop(\"System.Size\") == 3"));
		EXPECT_EQ(FILTER_ERROR_INVALID_PROPERTY_NAME, fe.errorCode);

		// no property system, no value (and no crash)
		CDiffContext bare(paths, 0);
		FilterExpression without;
		without.SetDiffContext(&bare);
		EXPECT_TRUE(without.Parse(std::string("LeftProp(\"Hash.MD5\") == \"") + kMd5Abc + "\""));
		EXPECT_FALSE(without.Evaluate(other));
	}

} // namespace
