#include <gtest/gtest.h>
#include <nb/err.h>
#include "skill/skill.h"
#include "skill/skill_parse.h"
#include "agent/tools/skill_activate.h"
#include "agent/tool.h"
#include <nb/file.h>
#include <nb/cleanup.h>
#include <nb/utf8.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <limits.h>
#include <sys/stat.h>
#include <unistd.h>
#include <vector>

class SkillParseTest : public ::testing::Test {
protected:
	struct skill_frontmatter fm;
	char *body;
	void SetUp() override {
		memset(&fm, 0, sizeof(fm));
		body = nullptr;
	}
	void TearDown() override {
		free(body);
	}
};

TEST_F(SkillParseTest, ParsePreservesExistingBodyOwnerAndFrontmatter)
{
	body = strdup("owned body");
	ASSERT_NE(body, nullptr);
	char *saved = body;
	strcpy(fm.name, "existing-name");
	const char *data = "---\nname: replacement\n---\nnew body";
	EXPECT_EQ(skill_parse(nullptr, data, strlen(data), &fm, &body), NB_ERR_EXISTS);
	EXPECT_EQ(body, saved);
	EXPECT_STREQ(body, "owned body");
	EXPECT_STREQ(fm.name, "existing-name");
}

TEST_F(SkillParseTest, MinimalFrontmatter) {
	const char *data =
		"---\n"
		"name: test-skill\n"
		"description: A test skill for unit testing.\n"
		"---\n"
		"# Test\n"
		"Body content here.\n";
	int rc = skill_parse(NULL, data, strlen(data), &fm, &body);
	EXPECT_EQ(rc, 0);
	EXPECT_STREQ(fm.name, "test-skill");
	EXPECT_STREQ(fm.description, "A test skill for unit testing.");
	ASSERT_NE(body, nullptr);
	EXPECT_NE(strstr(body, "# Test"), nullptr);
}

TEST_F(SkillParseTest, AllFields) {
	const char *data =
		"---\n"
		"name: full-skill\n"
		"description: A skill with all fields.\n"
		"license: MIT\n"
		"compatibility: Requires git\n"
		"allowed-tools: Bash(git:*) Read\n"
		"metadata:\n"
		"  author: test-org\n"
		"  version: \"1.0\"\n"
		"---\n"
		"Instructions here.\n";
	int rc = skill_parse(NULL, data, strlen(data), &fm, &body);
	EXPECT_EQ(rc, 0);
	EXPECT_STREQ(fm.name, "full-skill");
	EXPECT_STREQ(fm.license, "MIT");
	EXPECT_STREQ(fm.compatibility, "Requires git");
	EXPECT_STREQ(fm.allowed_tools, "Bash(git:*) Read");
	EXPECT_EQ(fm.metadata_count, 2);
	EXPECT_STREQ(fm.metadata[0].key, "author");
	EXPECT_STREQ(fm.metadata[0].value, "test-org");
	EXPECT_STREQ(fm.metadata[1].key, "version");
	EXPECT_STREQ(fm.metadata[1].value, "1.0");
}

TEST_F(SkillParseTest, NoClosingDelimiter) {
	const char *data = "---\nname: broken\n";
	int rc = skill_parse(NULL, data, strlen(data), &fm, &body);
	EXPECT_NE(rc, 0);
}

TEST_F(SkillParseTest, EmptyBody) {
	const char *data =
		"---\n"
		"name: empty-body\n"
		"description: No body.\n"
		"---\n";
	int rc = skill_parse(NULL, data, strlen(data), &fm, &body);
	EXPECT_EQ(rc, 0);
	EXPECT_STREQ(fm.name, "empty-body");
}

TEST_F(SkillParseTest, QuotedValues) {
	const char *data =
		"---\n"
		"name: quoted\n"
		"description: \"A description with: colons\"\n"
		"---\n";
	int rc = skill_parse(NULL, data, strlen(data), &fm, &body);
	EXPECT_EQ(rc, 0);
	EXPECT_STREQ(fm.name, "quoted");
	EXPECT_STREQ(fm.description, "A description with: colons");
}

TEST_F(SkillParseTest, BlockScalarChinese) {
	const char *data =
		"---\n"
		"name: 中文技能\n"
		"description: |\n"
		"  这是一个多行的中文描述。\n"
		"  第二行内容。\n"
		"---\n"
		"# 正文\n";
	int rc = skill_parse(NULL, data, strlen(data), &fm, &body);
	EXPECT_EQ(rc, 0);
	EXPECT_STREQ(fm.name, "中文技能");
	EXPECT_NE(strstr(fm.description, "这是一个多行的中文描述。"), nullptr);
	EXPECT_NE(strstr(fm.description, "第二行内容。"), nullptr);
}

TEST_F(SkillParseTest, EmptyValueFollowedByKey) {
	const char *data =
		"---\n"
		"name: x\n"
		"description:\n"
		"license: MIT\n"
		"---\n";
	int rc = skill_parse(NULL, data, strlen(data), &fm, &body);
	EXPECT_EQ(rc, 0);
	EXPECT_STREQ(fm.name, "x");
	EXPECT_STREQ(fm.license, "MIT");
}

TEST_F(SkillParseTest, NullInput) {
	int rc = skill_parse(NULL, nullptr, 0, &fm, &body);
	EXPECT_NE(rc, 0);
	rc = skill_parse(NULL, "---\nname:x\n---\n", 17, nullptr, &body);
	EXPECT_NE(rc, 0);
}

class SkillRegistryTest : public ::testing::Test {
protected:
	struct skill_registry reg;
	char tmpdir[256];
	void SetUp() override {
		skill_registry_init(NULL, &reg);
		snprintf(tmpdir, sizeof(tmpdir), "/tmp/morph_skill_test_%d", getpid());
		mkdir(tmpdir, 0755);
	}
	void TearDown() override {
		skill_registry_cleanup(&reg);
		rmdir(tmpdir);
	}
	void create_skill(const char *dir_name, const char *name,
			  const char *description, const char *body_text) {
		nb_buf skill_dir_buffer NB_CLEANUP(nb_buf_destroy) = {};
		int skill_dir_status = NB_OK;
		nb_buf manifest_path_buffer NB_CLEANUP(nb_buf_destroy) = {};
		int manifest_path_status = NB_OK;

		char skill_dir[512];
		ASSERT_EQ(((skill_dir_status =
				    nb_path_concat(&skill_dir_buffer, tmpdir, dir_name)) != NB_OK
				   ? skill_dir_status
			   : (skill_dir_status = nb_str_copy_to(nb_buf_str(&skill_dir_buffer),
								skill_dir, sizeof(skill_dir))) ==
					   NB_ERR_RANGE
				   ? NB_ERR_NAME_TOO_LONG
				   : skill_dir_status),
			  0);
		mkdir(skill_dir, 0755);
		char md_path[PATH_MAX];
		ASSERT_EQ(((manifest_path_status = nb_path_concat(&manifest_path_buffer, skill_dir,
								  "SKILL.md")) != NB_OK
				   ? manifest_path_status
			   : (manifest_path_status =
				      nb_str_copy_to(nb_buf_str(&manifest_path_buffer), md_path,
						     sizeof(md_path))) == NB_ERR_RANGE
				   ? NB_ERR_NAME_TOO_LONG
				   : manifest_path_status),
			  0);
		FILE *f = fopen(md_path, "w");
		ASSERT_NE(f, nullptr);
		fprintf(f, "---\nname: %s\ndescription: %s\n---\n%s\n",
			name, description, body_text ? body_text : "");
		fclose(f);
	}
	void remove_skill(const char *dir_name) {
		nb_buf skill_dir_buffer NB_CLEANUP(nb_buf_destroy) = {};
		int skill_dir_status = NB_OK;
		nb_buf manifest_path_buffer NB_CLEANUP(nb_buf_destroy) = {};
		int manifest_path_status = NB_OK;

		char skill_dir[512];
		ASSERT_EQ(((skill_dir_status =
				    nb_path_concat(&skill_dir_buffer, tmpdir, dir_name)) != NB_OK
				   ? skill_dir_status
			   : (skill_dir_status = nb_str_copy_to(nb_buf_str(&skill_dir_buffer),
								skill_dir, sizeof(skill_dir))) ==
					   NB_ERR_RANGE
				   ? NB_ERR_NAME_TOO_LONG
				   : skill_dir_status),
			  0);
		char md_path[PATH_MAX];
		ASSERT_EQ(((manifest_path_status = nb_path_concat(&manifest_path_buffer, skill_dir,
								  "SKILL.md")) != NB_OK
				   ? manifest_path_status
			   : (manifest_path_status =
				      nb_str_copy_to(nb_buf_str(&manifest_path_buffer), md_path,
						     sizeof(md_path))) == NB_ERR_RANGE
				   ? NB_ERR_NAME_TOO_LONG
				   : manifest_path_status),
			  0);
		unlink(md_path);
		rmdir(skill_dir);
	}
};

TEST_F(SkillRegistryTest, Init) {
	EXPECT_EQ(reg.count, 0);
}

TEST_F(SkillRegistryTest, DiscoverOne) {
	create_skill("my-skill", "my-skill", "A test skill.", "# Hello");
	int rc = skill_discover(&reg, tmpdir);
	EXPECT_EQ(rc, 1);
	EXPECT_EQ(reg.count, 1);
	EXPECT_STREQ(skill_entry_borrow_at(&reg, 0)->fm.name, "my-skill");
	EXPECT_STREQ(skill_entry_borrow_at(&reg, 0)->fm.description, "A test skill.");
	remove_skill("my-skill");
}

TEST_F(SkillRegistryTest, DiscoverMultiple) {
	create_skill("skill-a", "skill-a", "First skill.", "A");
	create_skill("skill-b", "skill-b", "Second skill.", "B");
	int rc = skill_discover(&reg, tmpdir);
	EXPECT_EQ(rc, 2);
	EXPECT_EQ(reg.count, 2);
	remove_skill("skill-a");
	remove_skill("skill-b");
}

TEST_F(SkillRegistryTest, GrowthBeyondSixtyFourKeepsBorrowedEntriesStable)
{
	create_skill("first", "first", "Original skill.", "Original instructions");
	ASSERT_EQ(skill_discover(&reg, tmpdir), 1);
	auto *first = skill_borrow(&reg, "first");
	ASSERT_NE(first, nullptr);
	ASSERT_EQ(skill_activate(first), 0);
	const char *body = first->body;
	for (int i = 0; i < 150; i++) {
		std::string name = "growth-" + std::to_string(i);
		create_skill(name.c_str(), name.c_str(), "Another skill.", "Body");
	}
	ASSERT_EQ(skill_discover(&reg, tmpdir), 150);
	EXPECT_EQ(reg.count, 151);
	EXPECT_EQ(skill_borrow(&reg, "first"), first);
	EXPECT_EQ(first->body, body);
	EXPECT_STREQ(first->body, "Original instructions\n");
	EXPECT_NE(skill_borrow(&reg, "growth-149"), nullptr);
	const struct skill_entry **sorted NB_CLEANUP(skill_entry_list_cleanup) = nullptr;
	ASSERT_EQ(skill_sorted_entries_create(&reg, &sorted), 0);
	EXPECT_EQ(sorted[0], first);
	for (int i = 0; i < 150; i++) {
		std::string name = "growth-" + std::to_string(i);
		remove_skill(name.c_str());
	}
	remove_skill("first");
}

TEST_F(SkillRegistryTest, RegistryCopiesOwnedBodyAndRejectsDuplicateWithoutMutation)
{
	struct skill_entry source = {};
	strcpy(source.fm.name, "copy");
	strcpy(source.fm.description, "Copied entry.");
	char *body NB_CLEANUP(nb_charp_cleanup) = strdup("Original body");
	ASSERT_NE(body, nullptr);
	source.body = body;
	source.enabled = 1;
	source.body_loaded = 1;
	ASSERT_EQ(skill_registry_add_copy(&reg, &source), 0);
	nb_charp_cleanup(&body);
	source.body = nullptr;
	auto *copy = skill_borrow(&reg, "copy");
	ASSERT_NE(copy, nullptr);
	EXPECT_STREQ(copy->body, "Original body");
	EXPECT_EQ(skill_registry_add_copy(&reg, &source), NB_ERR_EXISTS);
	EXPECT_EQ(reg.count, 1);
	EXPECT_EQ(skill_borrow(&reg, "copy"), copy);
}

TEST_F(SkillRegistryTest, BuiltinMorphUsageSkillExists) {
	struct skill_registry builtin;
	skill_registry_init(NULL, &builtin);
	int rc = skill_discover(&builtin, MORPH_TEST_SOURCE_DIR "/skills");
	ASSERT_GE(rc, 0);
	struct skill_entry *e = skill_borrow(&builtin, "morph-usage");
	ASSERT_NE(e, nullptr);
	EXPECT_NE(strstr(e->fm.description, "configure"), nullptr);
	skill_registry_cleanup(&builtin);
}

TEST_F(SkillRegistryTest, DiscoverNoSkillMd) {
	char nodir[512];
	snprintf(nodir, sizeof(nodir), "%s/no-skill", tmpdir);
	mkdir(nodir, 0755);
	int rc = skill_discover(&reg, tmpdir);
	EXPECT_EQ(rc, 0);
	rmdir(nodir);
}

TEST_F(SkillRegistryTest, DiscoverNonexistentDir) {
	int rc = skill_discover(&reg, "/tmp/nonexistent_dir_12345");
	EXPECT_EQ(rc, 0);
}

TEST_F(SkillRegistryTest, Lookup) {
	create_skill("find-me", "find-me", "Findable.", "X");
	skill_discover(&reg, tmpdir);
	struct skill_entry *e = skill_borrow(&reg, "find-me");
	ASSERT_NE(e, nullptr);
	EXPECT_STREQ(e->fm.name, "find-me");
	EXPECT_EQ(nb_map_get_cstr(reg.by_name, "find-me"), e);
	EXPECT_EQ(skill_borrow(&reg, "not-here"), nullptr);
	remove_skill("find-me");
}

TEST_F(SkillRegistryTest, ActivateAndDeactivate) {
	create_skill("act-me", "act-me", "Activatable.", "# Instructions\nDo stuff.");
	skill_discover(&reg, tmpdir);
	struct skill_entry *e = skill_borrow(&reg, "act-me");
	ASSERT_NE(e, nullptr);
	EXPECT_EQ(e->activated, 0);
	EXPECT_EQ(e->body_loaded, 0);

	int rc = skill_activate(e);
	EXPECT_EQ(rc, 0);
	EXPECT_EQ(e->activated, 1);
	EXPECT_EQ(e->body_loaded, 1);
	ASSERT_NE(e->body, nullptr);
	EXPECT_NE(strstr(e->body, "# Instructions"), nullptr);

	skill_deactivate(e);
	EXPECT_EQ(e->activated, 0);
	EXPECT_EQ(e->body_loaded, 0);
	EXPECT_EQ(e->body, nullptr);
	remove_skill("act-me");
}

TEST_F(SkillRegistryTest, ActivateIdempotent) {
	create_skill("idem", "idem", "Idempotent.", "Body");
	skill_discover(&reg, tmpdir);
	struct skill_entry *e = skill_borrow(&reg, "idem");
	ASSERT_NE(e, nullptr);
	skill_activate(e);
	int rc = skill_activate(e);
	EXPECT_EQ(rc, 0);
	remove_skill("idem");
}

TEST_F(SkillRegistryTest, BuildActivatedInstructions) {
	create_skill("s1", "s1", "Skill one.", "# One\nDo one.");
	create_skill("s2", "s2", "Skill two.", "# Two\nDo two.");
	skill_discover(&reg, tmpdir);
	skill_activate(skill_borrow(&reg, "s1"));
	skill_activate(skill_borrow(&reg, "s2"));
	char *instr = nullptr;
	ASSERT_EQ(skill_activated_instructions_create(&reg, &instr), 0);
	ASSERT_NE(instr, nullptr);
	EXPECT_NE(strstr(instr, "<skill name=\"s1\" "), nullptr);
	EXPECT_NE(strstr(instr, "# One"), nullptr);
	EXPECT_NE(strstr(instr, "<skill name=\"s2\" "), nullptr);
	EXPECT_NE(strstr(instr, "# Two"), nullptr);
	free(instr);
	remove_skill("s1");
	remove_skill("s2");
}

TEST_F(SkillRegistryTest, BuildCatalog) {
	create_skill("cat-a", "cat-a", "Catalog A.", "X");
	create_skill("cat-b", "cat-b", "Catalog B.", "Y");
	skill_discover(&reg, tmpdir);
	char buf[4096];
	int n = skill_build_catalog(&reg, buf, sizeof(buf));
	EXPECT_EQ(n, 2);
	EXPECT_NE(strstr(buf, "cat-a: Catalog A."), nullptr);
	EXPECT_NE(strstr(buf, "cat-b: Catalog B."), nullptr);
	remove_skill("cat-a");
	remove_skill("cat-b");
}

TEST_F(SkillRegistryTest, SortedOutputPreservesRegistryLookupPointers)
{
	create_skill("zeta", "zeta", "Last.", "Z body");
	ASSERT_EQ(skill_discover(&reg, tmpdir), 1);
	auto *zeta = skill_borrow(&reg, "zeta");
	create_skill("alpha", "alpha", "First.", "A body");
	ASSERT_EQ(skill_discover(&reg, tmpdir), 1);
	auto *alpha = skill_borrow(&reg, "alpha");
	ASSERT_EQ(skill_activate(zeta), 0);
	ASSERT_EQ(skill_activate(alpha), 0);
	const struct skill_entry *entries[2];
	EXPECT_EQ(skill_sorted_entries_borrow(&reg, entries, 1), NB_ERR_NO_SPACE);
	ASSERT_EQ(skill_sorted_entries_borrow(&reg, entries, 2), 2);
	EXPECT_EQ(entries[0], alpha);
	EXPECT_EQ(entries[1], zeta);
	EXPECT_EQ(skill_borrow(&reg, "zeta"), zeta);
	EXPECT_EQ(skill_borrow(&reg, "alpha"), alpha);
	EXPECT_EQ(skill_entry_borrow_at(&reg, 0), zeta);
	char catalog[4096];
	ASSERT_EQ(skill_build_catalog(&reg, catalog, sizeof(catalog)), 2);
	EXPECT_LT(strstr(catalog, "- alpha:"), strstr(catalog, "- zeta:"));
	char *instructions = nullptr;
	ASSERT_EQ(skill_activated_instructions_create(&reg, &instructions), 0);
	ASSERT_NE(instructions, nullptr);
	EXPECT_LT(strstr(instructions, "A body"), strstr(instructions, "Z body"));
	free(instructions);
	remove_skill("zeta");
	remove_skill("alpha");
}

TEST_F(SkillRegistryTest, DuplicateNameSkipped) {
	nb_buf manifest_path_buffer NB_CLEANUP(nb_buf_destroy) = {};
	int manifest_path_status = NB_OK;

	create_skill("dup-name", "dup-name", "First.", "A");
	skill_discover(&reg, tmpdir);
	EXPECT_EQ(reg.count, 1);
	char skill_dir2[512];
	snprintf(skill_dir2, sizeof(skill_dir2), "%s/dup-name-2", tmpdir);
	mkdir(skill_dir2, 0755);
	char md_path[PATH_MAX];
	ASSERT_EQ(
		((manifest_path_status =
			  nb_path_concat(&manifest_path_buffer, skill_dir2, "SKILL.md")) != NB_OK
			 ? manifest_path_status
		 : (manifest_path_status = nb_str_copy_to(nb_buf_str(&manifest_path_buffer),
							  md_path, sizeof(md_path))) == NB_ERR_RANGE
			 ? NB_ERR_NAME_TOO_LONG
			 : manifest_path_status),
		0);
	FILE *f = fopen(md_path, "w");
	ASSERT_NE(f, nullptr);
	fprintf(f, "---\nname: dup-name\ndescription: Second.\n---\nB\n");
	fclose(f);
	skill_discover(&reg, tmpdir);
	EXPECT_EQ(reg.count, 1);
	unlink(md_path);
	rmdir(skill_dir2);
	remove_skill("dup-name");
}

TEST_F(SkillRegistryTest, NullParams) {
	skill_registry_init(NULL, nullptr);
	skill_registry_cleanup(nullptr);
	EXPECT_EQ(skill_discover(nullptr, "/tmp"), NB_ERR_INVAL);
	EXPECT_EQ(skill_discover(&reg, nullptr), NB_ERR_INVAL);
	EXPECT_EQ(skill_borrow(nullptr, "x"), nullptr);
	EXPECT_EQ(skill_borrow(&reg, nullptr), nullptr);
	EXPECT_EQ(skill_activate(nullptr), NB_ERR_INVAL);
	skill_deactivate(nullptr);
	skill_deactivate_all(nullptr);
	char *instructions = nullptr;
	EXPECT_EQ(skill_activated_instructions_create(nullptr, &instructions), 0);
	EXPECT_EQ(instructions, nullptr);
	EXPECT_EQ(skill_build_catalog(nullptr, nullptr, 0), NB_ERR_INVAL);
}

class SkillActivateToolTest : public ::testing::Test {
protected:
	struct tool_registry tools;
	struct skill_registry skills;
	void SetUp() override {
		tool_registry_init(NULL, &tools);
		skill_registry_init(NULL, &skills);
	}
	void TearDown() override {
		skill_registry_cleanup(&skills);
		tool_registry_cleanup(&tools);
	}
	void create_skill_file(const char *root_dir, const char *dir_name,
			       const char *name, const char *body) {
		nb_buf skill_dir_buffer NB_CLEANUP(nb_buf_destroy) = {};
		int skill_dir_status = NB_OK;
		nb_buf manifest_path_buffer NB_CLEANUP(nb_buf_destroy) = {};
		int manifest_path_status = NB_OK;

		char skill_dir[PATH_MAX];
		ASSERT_EQ(((skill_dir_status =
				    nb_path_concat(&skill_dir_buffer, root_dir, dir_name)) != NB_OK
				   ? skill_dir_status
			   : (skill_dir_status = nb_str_copy_to(nb_buf_str(&skill_dir_buffer),
								skill_dir, sizeof(skill_dir))) ==
					   NB_ERR_RANGE
				   ? NB_ERR_NAME_TOO_LONG
				   : skill_dir_status),
			  0);
		mkdir(skill_dir, 0755);
		char md_path[PATH_MAX];
		ASSERT_EQ(((manifest_path_status = nb_path_concat(&manifest_path_buffer, skill_dir,
								  "SKILL.md")) != NB_OK
				   ? manifest_path_status
			   : (manifest_path_status =
				      nb_str_copy_to(nb_buf_str(&manifest_path_buffer), md_path,
						     sizeof(md_path))) == NB_ERR_RANGE
				   ? NB_ERR_NAME_TOO_LONG
				   : manifest_path_status),
			  0);
		FILE *f = fopen(md_path, "w");
		ASSERT_NE(f, nullptr);
		fprintf(f, "---\nname: %s\ndescription: Test skill.\n---\n%s\n",
			name, body);
		fclose(f);
	}
	void remove_skill_file(const char *root_dir, const char *dir_name) {
		nb_buf skill_dir_buffer NB_CLEANUP(nb_buf_destroy) = {};
		int skill_dir_status = NB_OK;
		nb_buf manifest_path_buffer NB_CLEANUP(nb_buf_destroy) = {};
		int manifest_path_status = NB_OK;

		char skill_dir[PATH_MAX];
		ASSERT_EQ(((skill_dir_status =
				    nb_path_concat(&skill_dir_buffer, root_dir, dir_name)) != NB_OK
				   ? skill_dir_status
			   : (skill_dir_status = nb_str_copy_to(nb_buf_str(&skill_dir_buffer),
								skill_dir, sizeof(skill_dir))) ==
					   NB_ERR_RANGE
				   ? NB_ERR_NAME_TOO_LONG
				   : skill_dir_status),
			  0);
		char md_path[PATH_MAX];
		ASSERT_EQ(((manifest_path_status = nb_path_concat(&manifest_path_buffer, skill_dir,
								  "SKILL.md")) != NB_OK
				   ? manifest_path_status
			   : (manifest_path_status =
				      nb_str_copy_to(nb_buf_str(&manifest_path_buffer), md_path,
						     sizeof(md_path))) == NB_ERR_RANGE
				   ? NB_ERR_NAME_TOO_LONG
				   : manifest_path_status),
			  0);
		unlink(md_path);
		rmdir(skill_dir);
	}
};

TEST_F(SkillActivateToolTest, RegisterTool) {
	int rc = skill_activate_init(&tools, &skills);
	EXPECT_EQ(rc, 0);
	struct tool_entry *e = tool_borrow(&tools, "activate_skill");
	ASSERT_NE(e, nullptr);
	EXPECT_STREQ(e->desc.name, "activate_skill");
}

TEST_F(SkillActivateToolTest, NullParams) {
	EXPECT_NE(skill_activate_init(nullptr, &skills), 0);
	EXPECT_NE(skill_activate_init(&tools, nullptr), 0);
}

TEST_F(SkillActivateToolTest, ExplicitPolicyIsTurnScoped)
{
	char tmpdir[256];
	snprintf(tmpdir, sizeof(tmpdir), "/tmp/morph_skill_policy_%d", getpid());
	ASSERT_EQ(mkdir(tmpdir, 0700), 0);
	create_skill_file(tmpdir, "review", "review", "Check bugs.");
	std::string agents = std::string(tmpdir) + "/review/agents";
	ASSERT_EQ(mkdir(agents.c_str(), 0700), 0);
	std::string policy = agents + "/morph.yaml";
	const char yaml[] = "policy:\n  allow_implicit_invocation: false # only by name";
	ASSERT_EQ(nb_file_write_all_atomic(policy.c_str(), yaml, sizeof(yaml) - 1,
					   nullptr, nullptr), NB_OK);
	ASSERT_EQ(skill_discover(&skills, tmpdir), 1);
	auto *entry = skill_borrow(&skills, "review");
	ASSERT_NE(entry, nullptr);
	ASSERT_TRUE(entry->explicit_only);
	char catalog[256];
	EXPECT_EQ(skill_build_catalog(&skills, catalog, sizeof(catalog)), 0);
	ASSERT_EQ(skill_activate_init(&tools, &skills), NB_OK);
	struct tool_result result;
	tool_result_init(&result);
	EXPECT_NE(tool_exec(&tools, "activate_skill", R"({"name":"review"})", &result), 0);
	EXPECT_FALSE(entry->body_loaded);
	tool_result_cleanup(&result);
	ASSERT_EQ(skill_select_mentions(&skills, "x$review $review-other \\$review"), NB_OK);
	EXPECT_FALSE(entry->mentioned);
	ASSERT_EQ(skill_select_mentions(&skills, "please $review $review"), NB_OK);
	EXPECT_TRUE(entry->mentioned);
	EXPECT_FALSE(entry->activated);
	char *instructions NB_CLEANUP(nb_charp_cleanup) = nullptr;
	ASSERT_EQ(skill_activated_instructions_create(&skills, &instructions), NB_OK);
	ASSERT_NE(instructions, nullptr);
	EXPECT_NE(strstr(instructions, "Check bugs."), nullptr);
	ASSERT_EQ(skill_select_mentions(&skills, "next"), NB_OK);
	EXPECT_FALSE(entry->mentioned);
	EXPECT_EQ(unlink(policy.c_str()), 0);
	EXPECT_EQ(rmdir(agents.c_str()), 0);
	remove_skill_file(tmpdir, "review");
	rmdir(tmpdir);
}

TEST_F(SkillActivateToolTest, ActivateViaTool) {
	char tmpdir[256];
	snprintf(tmpdir, sizeof(tmpdir), "/tmp/morph_skill_tool_test_%d", getpid());
	mkdir(tmpdir, 0755);
	create_skill_file(tmpdir, "review", "review", "# Review\nCheck bugs.");

	skill_discover(&skills, tmpdir);
	skill_activate_init(&tools, &skills);

	struct tool_result result;
	tool_result_init(&result);
	int rc = tool_exec(&tools, "activate_skill",
			   "{\"name\":\"review\"}", &result);
	EXPECT_EQ(rc, 0);
	ASSERT_NE(result.text.ptr, nullptr);
	ASSERT_NE(result.data, nullptr);
	cJSON *text = cJSON_GetObjectItem(result.data, "text");
	ASSERT_TRUE(cJSON_IsString(text));
	EXPECT_EQ(skill_borrow(&skills, "review")->activated, 1);
	EXPECT_EQ(strstr(text->valuestring, "Check bugs."), nullptr);
	EXPECT_STREQ(skill_borrow(&skills, "review")->body, "# Review\nCheck bugs.\n");
	tool_result_cleanup(&result);

	remove_skill_file(tmpdir, "review");
	rmdir(tmpdir);
}

TEST_F(SkillActivateToolTest, RegistryScopedSkillRegistry) {
	struct tool_registry other_tools;
	struct skill_registry other_skills;
	char tmpdir1[256];
	char tmpdir2[256];

	tool_registry_init(NULL, &other_tools);
	skill_registry_init(NULL, &other_skills);
	snprintf(tmpdir1, sizeof(tmpdir1),
		 "/tmp/morph_skill_tool_scope_a_%d", getpid());
	snprintf(tmpdir2, sizeof(tmpdir2),
		 "/tmp/morph_skill_tool_scope_b_%d", getpid());
	mkdir(tmpdir1, 0755);
	mkdir(tmpdir2, 0755);
	create_skill_file(tmpdir1, "first", "first", "First body.");
	create_skill_file(tmpdir2, "second", "second", "Second body.");

	skill_discover(&skills, tmpdir1);
	skill_discover(&other_skills, tmpdir2);
	ASSERT_EQ(skill_activate_init(&tools, &skills), 0);
	ASSERT_EQ(skill_activate_init(&other_tools, &other_skills), 0);

	struct tool_result result1;
	struct tool_result result2;
	tool_result_init(&result1);
	tool_result_init(&result2);

	EXPECT_EQ(tool_exec(&tools, "activate_skill",
		"{\"name\":\"first\"}", &result1), 0);
	EXPECT_EQ(tool_exec(&other_tools, "activate_skill",
		"{\"name\":\"second\"}", &result2), 0);
	ASSERT_NE(result1.text.ptr, nullptr);
	ASSERT_NE(result2.text.ptr, nullptr);
	EXPECT_EQ(strstr(result1.text.ptr, "First body."), nullptr);
	EXPECT_STREQ(skill_borrow(&skills, "first")->body, "First body.\n");
	EXPECT_EQ(strstr(result2.text.ptr, "Second body."), nullptr);
	EXPECT_STREQ(skill_borrow(&other_skills, "second")->body, "Second body.\n");

	tool_result_cleanup(&result1);
	tool_result_cleanup(&result2);
	remove_skill_file(tmpdir1, "first");
	remove_skill_file(tmpdir2, "second");
	rmdir(tmpdir1);
	rmdir(tmpdir2);
	skill_registry_cleanup(&other_skills);
	tool_registry_cleanup(&other_tools);
}

TEST_F(SkillActivateToolTest, ActivateNotFound) {
	skill_activate_init(&tools, &skills);
	struct tool_result result;
	tool_result_init(&result);
	int rc = tool_exec(&tools, "activate_skill",
			   "{\"name\":\"nonexistent\"}", &result);
	EXPECT_NE(rc, 0);
	tool_result_cleanup(&result);
}

TEST_F(SkillActivateToolTest, ActivateMissingName) {
	skill_activate_init(&tools, &skills);
	struct tool_result result;
	tool_result_init(&result);
	int rc = tool_exec(&tools, "activate_skill", "{}", &result);
	EXPECT_NE(rc, 0);
	tool_result_cleanup(&result);
}

class SkillParseFrontmatterTest : public ::testing::Test {
protected:
	struct skill_frontmatter fm;
	char tmppath[256];
	void SetUp() override {
		memset(&fm, 0, sizeof(fm));
		snprintf(tmppath, sizeof(tmppath),
			 "/tmp/morph_frontmatter_test_%d.md", getpid());
	}
	void TearDown() override {
		unlink(tmppath);
	}
	void write_file(const char *content) {
		FILE *f = fopen(tmppath, "w");
		ASSERT_NE(f, nullptr);
		fputs(content, f);
		fclose(f);
	}
};

TEST_F(SkillParseFrontmatterTest, BasicFrontmatter) {
	write_file(
		"---\n"
		"name: test-fm\n"
		"description: A frontmatter-only test.\n"
		"---\n"
		"# Body\n"
		"This body should not be read.\n");
	int rc = skill_parse_frontmatter(NULL, tmppath, &fm);
	EXPECT_EQ(rc, 0);
	EXPECT_STREQ(fm.name, "test-fm");
	EXPECT_STREQ(fm.description, "A frontmatter-only test.");
}

TEST_F(SkillParseFrontmatterTest, AllFields) {
	write_file(
		"---\n"
		"name: full-fm\n"
		"description: Full frontmatter.\n"
		"license: MIT\n"
		"compatibility: Requires git\n"
		"allowed-tools: Bash(git:*) Read\n"
		"metadata:\n"
		"  author: test\n"
		"  version: \"1.0\"\n"
		"---\n"
		"Big body here.\n");
	int rc = skill_parse_frontmatter(NULL, tmppath, &fm);
	EXPECT_EQ(rc, 0);
	EXPECT_STREQ(fm.name, "full-fm");
	EXPECT_STREQ(fm.license, "MIT");
	EXPECT_STREQ(fm.compatibility, "Requires git");
	EXPECT_STREQ(fm.allowed_tools, "Bash(git:*) Read");
	EXPECT_EQ(fm.metadata_count, 2);
	EXPECT_STREQ(fm.metadata[0].key, "author");
	EXPECT_STREQ(fm.metadata[0].value, "test");
}

TEST_F(SkillParseFrontmatterTest, LargeBodySkipped) {
	std::string content = "---\nname: big-body\ndescription: Has big body.\n---\n";
	for (int i = 0; i < 10000; i++)
		content += "Line of body content that should be skipped.\n";
	write_file(content.c_str());
	int rc = skill_parse_frontmatter(NULL, tmppath, &fm);
	EXPECT_EQ(rc, 0);
	EXPECT_STREQ(fm.name, "big-body");
	EXPECT_STREQ(fm.description, "Has big body.");
}

TEST_F(SkillParseFrontmatterTest, UnicodeDescriptionUsesCharacterLimit)
{
	std::string description;
	for (int i = 0; i < SKILL_DESC_MAX_CHARS; i++)
		description += "界";
	std::string content = "---\nname: unicode\ndescription: " + description + "\n---\nBody\n";
	write_file(content.c_str());
	ASSERT_EQ(skill_parse_frontmatter(NULL, tmppath, &fm), 0);
	EXPECT_STREQ(fm.description, description.c_str());
	EXPECT_EQ(nb_utf8_validate(nb_str_from_cstr(fm.description), NULL), NB_UTF8_OK);
	description += "界";
	content = "---\nname: unicode\ndescription: " + description + "\n---\nBody\n";
	write_file(content.c_str());
	EXPECT_EQ(skill_parse_frontmatter(NULL, tmppath, &fm), NB_ERR_TOO_BIG);
}

TEST_F(SkillParseFrontmatterTest, LongSingleMetadataLineIsNotSplitByReader)
{
	std::string metadata;
	for (int i = 0; i < 1023; i++)
		metadata += "😀";
	std::string content = "---\nname: long-line\ndescription: Full metadata\nallowed-tools: " +
		metadata + "\n---\nBody\n";
	write_file(content.c_str());
	ASSERT_EQ(skill_parse_frontmatter(NULL, tmppath, &fm), 0);
	EXPECT_STREQ(fm.allowed_tools, metadata.c_str());
}

TEST_F(SkillParseTest, OversizedFieldsAndMetadataCountsReturnExplicitErrors)
{
	std::string name(SKILL_NAME_MAX_CHARS + 1, 'n');
	std::string content = "---\nname: " + name + "\ndescription: Test\n---\nBody\n";
	EXPECT_EQ(skill_parse(NULL, content.c_str(), content.size(), &fm, &body), NB_ERR_TOO_BIG);
	EXPECT_EQ(body, nullptr);
	content = "---\nname: metadata\ndescription: Test\nmetadata:\n";
	for (int i = 0; i < SKILL_METADATA_MAX + 1; i++)
		content += "  key" + std::to_string(i) + ": value\n";
	content += "---\nBody\n";
	EXPECT_EQ(skill_parse(NULL, content.c_str(), content.size(), &fm, &body), NB_ERR_TOO_BIG);
	EXPECT_EQ(body, nullptr);
}

TEST_F(SkillParseTest, InvalidUtf8MetadataIsRejected)
{
	std::string content = "---\nname: invalid\ndescription: broken";
	content.push_back(static_cast<char>(0xe4));
	content += "\n---\nBody\n";
	EXPECT_EQ(skill_parse(NULL, content.c_str(), content.size(), &fm, &body), NB_ERR_FORMAT);
	EXPECT_EQ(body, nullptr);
}

TEST_F(SkillParseTest, BoundedInputDoesNotRequireTerminatingNul)
{
	std::string text = "---\nname: bounded\ndescription: Complete metadata\n---\nFull body";
	std::vector<char> bytes(text.begin(), text.end());
	ASSERT_EQ(skill_parse(NULL, bytes.data(), bytes.size(), &fm, &body), 0);
	EXPECT_STREQ(fm.name, "bounded");
	EXPECT_STREQ(body, "Full body");
}

TEST_F(SkillParseTest, ClosingDelimiterAndTrailingNewlinesMayEndAtBufferBoundary)
{
	for (const char *ending : {"---", "---\n", "---\r\n\n"}) {
		std::string text = "---\nname: bounded\ndescription: No body\n";
		text += ending;
		std::vector<char> bytes(text.begin(), text.end());
		EXPECT_EQ(skill_parse(NULL, bytes.data(), bytes.size(), &fm, &body), 0);
		EXPECT_EQ(body, nullptr);
	}
}

TEST_F(SkillParseTest, UnterminatedFrontmatterNewlinesStayWithinTheSuppliedLength)
{
	const char bytes[] = {'-', '-', '-', '\n', '\r', '\n'};
	EXPECT_EQ(skill_parse(NULL, bytes, sizeof(bytes), &fm, &body), NB_ERR_PARSE);
	EXPECT_EQ(body, nullptr);
}

TEST_F(SkillParseFrontmatterTest, NoClosingDelimiter) {
	write_file("---\nname: broken\ndescription: No close.\n");
	int rc = skill_parse_frontmatter(NULL, tmppath, &fm);
	EXPECT_NE(rc, 0);
}

TEST_F(SkillParseFrontmatterTest, NoOpeningDelimiter) {
	write_file("name: nope\ndescription: Bad.\n---\n");
	int rc = skill_parse_frontmatter(NULL, tmppath, &fm);
	EXPECT_NE(rc, 0);
}

TEST_F(SkillParseFrontmatterTest, EmptyFile) {
	write_file("");
	int rc = skill_parse_frontmatter(NULL, tmppath, &fm);
	EXPECT_NE(rc, 0);
}

TEST_F(SkillParseFrontmatterTest, NonexistentFile) {
	int rc = skill_parse_frontmatter(NULL, "/tmp/nonexistent_12345.md", &fm);
	EXPECT_NE(rc, 0);
}

TEST_F(SkillParseFrontmatterTest, NullParams) {
	struct skill_frontmatter tmp;
	EXPECT_NE(skill_parse_frontmatter(NULL, nullptr, &tmp), 0);
	EXPECT_NE(skill_parse_frontmatter(NULL, "/tmp/x", nullptr), 0);
}

TEST_F(SkillParseFrontmatterTest, BlockScalarDescription) {
	write_file(
		"---\n"
		"name: block-fm\n"
		"description: |\n"
		"  Line one.\n"
		"  Line two.\n"
		"---\n"
		"Body.\n");
	int rc = skill_parse_frontmatter(NULL, tmppath, &fm);
	EXPECT_EQ(rc, 0);
	EXPECT_STREQ(fm.name, "block-fm");
	EXPECT_NE(strstr(fm.description, "Line one."), nullptr);
	EXPECT_NE(strstr(fm.description, "Line two."), nullptr);
}
