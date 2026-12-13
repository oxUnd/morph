#include <gtest/gtest.h>
#include "runtime/input_reference.h"
#include <nb/err.h>

TEST(InputReferenceTest, SharesFileCanvasFrameAndTemplateIdentity)
{
	struct input_reference value = {};
	ASSERT_EQ(input_reference_parse("morph-file://workspace/a.png", "ses_current", &value), NB_OK);
	EXPECT_STREQ(value.path, "a.png");
	ASSERT_EQ(input_reference_parse("morph-canvas://ses_current/frame", nullptr, &value), NB_OK);
	EXPECT_STREQ(value.item, "frame");
	ASSERT_EQ(input_reference_parse("files://uploads/a%20b.png", "ses_current", &value), NB_OK);
	EXPECT_STREQ(value.root, "workspace");
	EXPECT_STREQ(value.path, "uploads/a b.png");
	ASSERT_EQ(input_reference_parse("files://output/video.mp4", nullptr, &value), NB_OK);
	EXPECT_STREQ(value.root, "output");
	ASSERT_EQ(input_reference_parse("canvas://card-id", "ses_current", &value), NB_OK);
	EXPECT_STREQ(value.session, "ses_current");
	EXPECT_STREQ(value.item, "card-id");
	ASSERT_EQ(input_reference_parse("canvas://ses_other/frame?version=v%3A1", nullptr, &value), NB_OK);
	EXPECT_STREQ(value.version, "v:1");
	ASSERT_EQ(input_reference_parse("canvas://ses_other", nullptr, &value), NB_OK);
	EXPECT_STREQ(value.item, "");
	ASSERT_EQ(input_reference_parse("canvas://current/templates/story/frame", "ses_current", &value), NB_OK);
	EXPECT_STREQ(value.template_id, "story");
	EXPECT_STREQ(value.item, "frame");
}

TEST(InputReferenceTest, RejectsAmbiguousUnsafeAndUnknownReferencesWithoutChangingOutput)
{
	const char *const invalid[] = {"files://../secret", "files://workspace/%2e%2e/secret",
		"files:///secret", "files://a//b", "files://%00", "files://x?version=1",
		"canvas://current", "canvas://ses_a/a/b", "canvas://ses_a/%2fsecret",
		"canvas://ses_a/a?version=", "canvas://ses_a/a?version=x&version=y",
		"canvas://ses_a/templates", "canvas://ses_a/", "https://example.com"};
	for (const char *uri : invalid) {
		struct input_reference value = {};
		value.path[0] = 'x';
		EXPECT_NE(input_reference_parse(uri, nullptr, &value), NB_OK) << uri;
		EXPECT_EQ(value.path[0], 'x');
	}
}
