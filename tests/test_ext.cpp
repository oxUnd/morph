#include <gtest/gtest.h>
extern "C" {
#include "ext/ext.h"
#include "ext/install.h"
#include "ext/manifest.h"
#include "ipc/jsonrpc.h"
#include "sandbox/loader.h"
#include <nb/file.h>
#include <nb/cleanup.h>
#include "errors.h"
}
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>
#include <sys/stat.h>
#include <unistd.h>

static int test_cmd(const std::string &cmd)
{
	int status = system(cmd.c_str());
	if (status == -1)
		return -1;
	return status;
}

static void write_text(const std::string &path, const std::string &text)
{
	ASSERT_EQ(nb_file_write_all(path.c_str(), text.c_str(), text.size(), NULL), 0);
}

static void mkdir_p(const std::string &path)
{
	ASSERT_EQ(nb_file_mkdir(path.c_str(), true, NULL), 0);
}

TEST(ExtSourceParseTest, ParsesGithubSourceWithRefAndSubdir)
{
	struct ext_source src;
	ASSERT_EQ(ext_source_parse(
		"github:morph-ai/exts@v1.2.0//tools/translate", &src), 0);
	EXPECT_STREQ(src.owner, "morph-ai");
	EXPECT_STREQ(src.repo, "exts");
	EXPECT_STREQ(src.ref, "v1.2.0");
	EXPECT_STREQ(src.subdir, "tools/translate");
}

TEST(ExtSourceParseTest, DefaultsRefToHead)
{
	struct ext_source src;
	ASSERT_EQ(ext_source_parse("github:morph-ai/exts//translate", &src), 0);
	EXPECT_STREQ(src.ref, "HEAD");
	EXPECT_STREQ(src.subdir, "translate");
}

TEST(ExtSourceParseTest, ParsesGithubTreeUrl)
{
	struct ext_source src;
	ASSERT_EQ(ext_source_parse(
		"https://github.com/oxUnd/morph/tree/main/exts/locate",
		&src), 0);
	EXPECT_STREQ(src.owner, "oxUnd");
	EXPECT_STREQ(src.repo, "morph");
	EXPECT_STREQ(src.ref, "main");
	EXPECT_STREQ(src.subdir, "exts/locate");
}

TEST(ExtSourceParseTest, RejectsUnsafeSubdir)
{
	struct ext_source src;
	EXPECT_EQ(ext_source_parse("github:morph-ai/exts//../bad", &src), NB_ERR_INVAL);
	EXPECT_EQ(ext_source_parse("github:morph-ai/exts///abs", &src), NB_ERR_INVAL);
}

TEST(ExtManifestTest, ParsesFrontsCategoriesAndBuildCommand)
{
	const char *data =
		"name = \"demo\"\n"
		"version = \"0.1.0\"\n"
		"description = \"Demo ext\"\n"
		"entry = \"bin/demo\"\n"
		"fronts = [\"cli\", \"fastcgi\"]\n"
		"categories = [\"text\", \"workflow\"]\n"
		"[build]\n"
		"command = \"make build\"\n";
	struct ext_manifest m NB_CLEANUP(ext_manifest_cleanup) = {};
	ASSERT_EQ(manifest_parse(NULL, data, &m), 0);
	EXPECT_STREQ(m.type, "exec");
	EXPECT_STREQ(m.entry, "bin/demo");
	ASSERT_EQ(m.fronts_count, 2);
	EXPECT_STREQ(m.fronts[0], "cli");
	EXPECT_STREQ(m.fronts[1], "fastcgi");
	ASSERT_EQ(m.categories_count, 2);
	EXPECT_STREQ(m.categories[0], "text");
	EXPECT_STREQ(m.categories[1], "workflow");
	EXPECT_STREQ(m.build_command, "make build");
	EXPECT_TRUE(ext_manifest_supports_front(&m, "cli"));
	EXPECT_FALSE(ext_manifest_supports_front(&m, "ios"));
	ext_manifest_cleanup(&m);
}

TEST(ExtManifestTest, MissingFrontsMeansAllFronts)
{
	const char *data =
		"name = \"legacy\"\n"
		"entry = \"legacy.sh\"\n";
	struct ext_manifest m NB_CLEANUP(ext_manifest_cleanup) = {};
	ASSERT_EQ(manifest_parse(NULL, data, &m), 0);
	EXPECT_TRUE(ext_manifest_supports_front(&m, "cli"));
	EXPECT_TRUE(ext_manifest_supports_front(&m, "fastcgi"));
	ext_manifest_cleanup(&m);
}

TEST(ExtManifestTest, ExecContextIsAnExplicitBooleanForExecutablePackages)
{
	struct ext_manifest manifest NB_CLEANUP(ext_manifest_cleanup) = {};
	EXPECT_EQ(manifest_parse(nullptr, "type='exec'\nexec_context='yes'\n", &manifest),
		NB_ERR_INVAL);
	EXPECT_EQ(manifest_parse(nullptr, "type='so'\nexec_context=true\n", &manifest),
		NB_ERR_INVAL);
	ASSERT_EQ(manifest_parse(nullptr, "type='exec'\nexec_context=true\n", &manifest), NB_OK);
	EXPECT_TRUE(manifest.exec_context);
}

TEST(ExtManifestTest, ParsesNamedSandboxCapabilities)
{
	const char *data =
		"name = \"capable\"\n"
		"entry = \"capable.sh\"\n"
		"sandbox_capabilities = [\"exec\", \"pty\", "
		"\"process_info\", \"ipc\", \"temporary_directory\"]\n";
	struct ext_manifest m NB_CLEANUP(ext_manifest_cleanup) = {};

	ASSERT_EQ(manifest_parse(NULL, data, &m), 0);
	EXPECT_NE(m.permissions & EXT_PERM_EXEC, 0U);
	EXPECT_NE(m.permissions & EXT_PERM_PTY, 0U);
	EXPECT_NE(m.permissions & EXT_PERM_PROCESS_INFO, 0U);
	EXPECT_NE(m.permissions & EXT_PERM_IPC, 0U);
	EXPECT_NE(m.permissions & EXT_PERM_TEMP, 0U);
	ext_manifest_cleanup(&m);
}

TEST(ExtManifestTest, GpuIsOptInAndVideoRequiresExecutableContext)
{
	struct ext_manifest manifest NB_CLEANUP(ext_manifest_cleanup) = {};
	ASSERT_EQ(manifest_parse(nullptr, "permissions=511\n", &manifest), NB_OK);
	EXPECT_FALSE(manifest.allow_gpu);
	ext_manifest_cleanup(&manifest);
	EXPECT_EQ(manifest_parse(nullptr, "video_transform=true\n", &manifest), NB_ERR_INVAL);
	EXPECT_EQ(manifest_parse(nullptr,
		"exec_context=true\nvideo_transform='true'\n", &manifest), NB_ERR_INVAL);
	EXPECT_EQ(manifest_parse(nullptr,
		"exec_context=true\npurpose='guardrail'\nvideo_transform=true\n", &manifest),
		NB_ERR_INVAL);
}

TEST(ExtRuntimeTest, DepthSandboxUsesGpuWithoutEnablingDevelopmentRuntime)
{
	struct ext extension NB_CLEANUP(ext_unload) = {};
	struct sandbox_config config NB_CLEANUP(sandbox_config_cleanup) = {};
	nb_buf summary NB_CLEANUP(nb_buf_destroy) = {};
	std::string dir = std::string(MORPH_TEST_SOURCE_DIR) + "/exts/vid-depth";
	ASSERT_EQ(ext_load(nullptr, &extension, dir.c_str()), NB_OK);
	ASSERT_TRUE(extension.manifest.video_transform);
	ASSERT_TRUE(extension.manifest.allow_gpu);
	ASSERT_EQ(manifest_install_summary(&extension.manifest, &summary), NB_OK);
	EXPECT_NE(strstr(nb_buf_cstr(&summary), " gpu"), nullptr);
	EXPECT_NE(strstr(nb_buf_cstr(&summary), "Video transform:"), nullptr);
	ASSERT_EQ(ext_sandbox_config_prepare(&extension, &config), NB_OK);
	EXPECT_TRUE(config.allow_gpu);
	EXPECT_FALSE(config.network_access);
	EXPECT_FALSE(config.development_runtime);
	EXPECT_FALSE(config.allow_temp);
	EXPECT_EQ(config.write_paths_count, 0);
	EXPECT_EQ(config.delete_paths_count, 0);
	char *output NB_CLEANUP(nb_charp_cleanup) = nullptr;
	EXPECT_EQ(ext_run(&extension, "{}", &output), NB_ERR_INVAL);
}

TEST(ExtManifestTest, RejectsUnknownSandboxCapability)
{
	const char *data =
		"name = \"bad-capability\"\n"
		"entry = \"bad.sh\"\n"
		"sandbox_capabilities = [\"unrestricted_device\"]\n";
	struct ext_manifest m NB_CLEANUP(ext_manifest_cleanup) = {};

	EXPECT_EQ(manifest_parse(NULL, data, &m), NB_ERR_INVAL);
}

TEST(ExtManifestTest, NamedFilesystemRequiresAllowedPaths)
{
	const char *data =
		"name = \"bad-filesystem\"\n"
		"entry = \"bad.sh\"\n"
		"sandbox_capabilities = [\"filesystem\"]\n";
	struct ext_manifest m NB_CLEANUP(ext_manifest_cleanup) = {};

	EXPECT_EQ(manifest_parse(NULL, data, &m), NB_ERR_INVAL);
}

TEST(ExtManifestTest, InstallationReviewExplainsNativeTrustAndLegacyCapabilities)
{
	struct ext_manifest manifest NB_CLEANUP(ext_manifest_cleanup) = {};
	nb_buf summary NB_CLEANUP(nb_buf_destroy) = {};
	ASSERT_EQ(manifest_parse(nullptr,
		"name='native-review'\ntype='so'\nentry='probe.so'\npermissions=511\n"
		"allowed_paths=['~/Pictures']\n", &manifest), NB_OK);
	ASSERT_EQ(manifest_install_summary(&manifest, &summary), NB_OK);
	std::string review(nb_buf_cstr(&summary));
	EXPECT_NE(review.find("native (trusted in-process code)"), std::string::npos);
	EXPECT_NE(review.find("network filesystem exec environment pty process_info ipc "
		"temporary_directory"), std::string::npos);
	EXPECT_NE(review.find("unknown(0x100)"), std::string::npos);
	EXPECT_NE(review.find("~/Pictures"), std::string::npos);
	EXPECT_NE(review.find("all inherited variables"), std::string::npos);
	EXPECT_NE(review.find("not an OS sandbox"), std::string::npos);
}

TEST(ExtManifestTest, ExampleExtManifestsFollowInstallSchema)
{
	const std::vector<std::string> dirs = {
		"exts/guardrail-agent-ui-tags",
		"exts/demo-translate",
		"exts/demo-upper",
		"exts/demo-guardrail-pii",
		"exts/locate",
		"exts/vid-depth",
		"exts/vid-depth",
	};

	for (const auto &dir : dirs) {
		struct ext_manifest m NB_CLEANUP(ext_manifest_cleanup) = {};
		std::string full_dir = std::string(MORPH_TEST_SOURCE_DIR) +
			"/" + dir;
		std::string manifest = full_dir + "/manifest.toml";
		ASSERT_EQ(manifest_parse_file(NULL, manifest.c_str(), &m), 0) << manifest;
		EXPECT_STRNE(m.name, "") << manifest;
		EXPECT_STRNE(m.entry, "") << manifest;
		EXPECT_GT(m.fronts_count, 0) << manifest;
		EXPECT_GT(m.categories_count, 0) << manifest;

		if (m.build_command[0]) {
			EXPECT_STRNE(m.build_command, "") << manifest;
		} else {
			EXPECT_TRUE(nb_file_exists((full_dir + "/" + m.entry).c_str())) << manifest;
		}
		ext_manifest_cleanup(&m);
	}
}

TEST(ExtRuntimeTest, ExecExtensionSandboxCanReadItsOwnEntry)
{
	struct ext extension NB_CLEANUP(ext_unload) = {};
	struct sandbox_config config NB_CLEANUP(sandbox_config_cleanup) = {};
	std::string directory = std::string(MORPH_TEST_SOURCE_DIR) +
		"/tests/fixtures/exec-sandbox";
	char cwd[PATH_MAX];

	ASSERT_NE(getcwd(cwd, sizeof(cwd)), nullptr);
	ASSERT_EQ(ext_load(NULL, &extension, directory.c_str()), 0);
	ASSERT_EQ(ext_sandbox_config_prepare(&extension, &config), 0);
	ASSERT_EQ(config.read_paths_count, 2);
	EXPECT_TRUE(nb_path_is_within(extension.exec_path, config.read_paths[0], true));
	EXPECT_TRUE(nb_path_is_within(cwd, config.read_paths[1], true));
	EXPECT_EQ(config.write_paths_count, 0);
	EXPECT_EQ(config.delete_paths_count, 0);
	EXPECT_TRUE(config.process_exec);
	ext_sandbox_config_cleanup(&config);
	ext_unload(&extension);
}

TEST(ExtManifestTest, OccupiedOwnerIsRejectedWithoutLosingItsStorage)
{
	struct ext_manifest manifest NB_CLEANUP(ext_manifest_cleanup) = {};
	ASSERT_EQ(manifest_parse(NULL, "name = \"original\"\nfronts = [\"cli\"]\n", &manifest), 0);
	char *schema = manifest.input_schema;
	char **fronts = manifest.fronts;
	EXPECT_EQ(manifest_parse(NULL, "name = \"replacement\"\n", &manifest), NB_ERR_EXISTS);
	EXPECT_EQ(manifest_parse_file(NULL, "/missing/manifest.toml", &manifest), NB_ERR_EXISTS);
	EXPECT_EQ(manifest.input_schema, schema);
	EXPECT_EQ(manifest.fronts, fronts);
	EXPECT_STREQ(manifest.name, "original");
	ASSERT_EQ(manifest.fronts_count, 1);
	EXPECT_STREQ(manifest.fronts[0], "cli");
}

TEST(ExtManifestTest, FailurePreservesAnEmptyOwnersMetadata)
{
	struct ext_manifest manifest NB_CLEANUP(ext_manifest_cleanup) = {};
	strcpy(manifest.name, "untouched");
	manifest.max_cpu_seconds = 19;
	const char *invalid = "name = \"partial\"\n"
			      "sandbox_capabilities = [\"filesystem\"]\n";
	EXPECT_EQ(manifest_parse(NULL, invalid, &manifest), NB_ERR_INVAL);
	EXPECT_STREQ(manifest.name, "untouched");
	EXPECT_EQ(manifest.max_cpu_seconds, 19);
	EXPECT_EQ(manifest.input_schema, nullptr);
	EXPECT_EQ(manifest.fronts, nullptr);
	EXPECT_EQ(manifest_parse(NULL, "invalid = [", &manifest), NB_ERR_PARSE);
	EXPECT_STREQ(manifest.name, "untouched");
	EXPECT_EQ(manifest_parse_file(NULL, "/missing/manifest.toml", &manifest), NB_ERR_NOT_FOUND);
	EXPECT_STREQ(manifest.name, "untouched");
}

TEST(ExtRuntimeTest, LoadPreservesExistingOwnerAndRebindsDescriptorViews)
{
	struct ext extension NB_CLEANUP(ext_unload) = {};
	std::string directory = std::string(MORPH_TEST_SOURCE_DIR) + "/tests/fixtures/exec-sandbox";
	ASSERT_EQ(ext_load(NULL, &extension, directory.c_str()), 0);
	EXPECT_EQ(extension.tool_desc.name, extension.manifest.name);
	EXPECT_EQ(extension.tool_desc.description, extension.manifest.description);
	EXPECT_EQ(extension.tool_desc.input_schema, extension.manifest.input_schema);
	char *schema = extension.manifest.input_schema;
	EXPECT_EQ(ext_load(NULL, &extension, "/missing/extension"), NB_ERR_EXISTS);
	EXPECT_EQ(extension.manifest.input_schema, schema);
	EXPECT_EQ(extension.tool_desc.name, extension.manifest.name);
	EXPECT_TRUE(extension.enabled);
}

TEST(ExtRuntimeTest, FailedLoadDoesNotPublishAPartialOwner)
{
	struct ext extension NB_CLEANUP(ext_unload) = {};
	strcpy(extension.path, "untouched");
	char temporary[] = "/tmp/morph_ext_owner_XXXXXX";
	char *directory = mkdtemp(temporary);
	ASSERT_NE(directory, nullptr);
	std::string manifest_path = std::string(directory) + "/manifest.toml";
	write_text(manifest_path, "name = \"partial\"\nentry = \"missing\"\n"
				  "fronts = [\"cli\"]\n");
	int rc = ext_load(NULL, &extension, directory);
	EXPECT_EQ(unlink(manifest_path.c_str()), 0);
	EXPECT_EQ(rmdir(directory), 0);
	EXPECT_EQ(rc, NB_ERR_NOT_FOUND);
	EXPECT_STREQ(extension.path, "untouched");
	EXPECT_EQ(extension.manifest.input_schema, nullptr);
	EXPECT_EQ(extension.tool_desc.name, nullptr);
	EXPECT_FALSE(extension.enabled);
}

static int ext_test_native_run(const char *args, char **result)
{
	*result = strdup(args);
	return *result ? 0 : NB_ERR_NOMEM;
}

TEST(ExtRuntimeTest, ExecutionRejectsAnOccupiedResultOwner)
{
	struct ext extension = {};
	extension.enabled = 1;
	extension.run = ext_test_native_run;
	char *result NB_CLEANUP(nb_charp_cleanup) = strdup("original");
	ASSERT_NE(result, nullptr);
	char *original = result;
	EXPECT_EQ(ext_run(&extension, "{}", &result), NB_ERR_EXISTS);
	EXPECT_EQ(result, original);
	EXPECT_STREQ(result, "original");
	nb_charp_cleanup(&result);
	ASSERT_EQ(ext_run(&extension, "{\"ok\":true}", &result), 0);
	EXPECT_STREQ(result, "{\"ok\":true}");
}

TEST(ExtJsonRpcTest, ParsedResponseOwnsStorageAfterInputIsReleased)
{
	struct jsonrpc_response response NB_CLEANUP(jsonrpc_response_free) = {};
	char *input NB_CLEANUP(nb_charp_cleanup) =
		strdup("{\"id\":7,\"result\":{\"message\":\"independent\"}}");
	ASSERT_NE(input, nullptr);
	ASSERT_EQ(jsonrpc_response_copy(input, &response), 0);
	nb_charp_cleanup(&input);
	EXPECT_EQ(response.id, 7);
	EXPECT_STREQ(response.result_json, "{\"message\":\"independent\"}");
	jsonrpc_response_free(&response);
	input = strdup("{\"error\":{\"code\":-5,\"message\":\"independent error\"}}");
	ASSERT_NE(input, nullptr);
	ASSERT_EQ(jsonrpc_response_copy(input, &response), 0);
	nb_charp_cleanup(&input);
	EXPECT_TRUE(response.has_error);
	EXPECT_EQ(response.error_code, -5);
	EXPECT_STREQ(response.error_message, "independent error");
}

TEST(ExtJsonRpcTest, RejectedAndInvalidResponsesPreserveOutput)
{
	struct jsonrpc_response response NB_CLEANUP(jsonrpc_response_free) = {};
	ASSERT_EQ(jsonrpc_response_copy("{\"result\":\"original\"}", &response), 0);
	char *original = response.result_json;
	EXPECT_EQ(jsonrpc_response_copy("{\"result\":\"new\"}", &response), NB_ERR_EXISTS);
	EXPECT_EQ(response.result_json, original);
	EXPECT_STREQ(response.result_json, "\"original\"");
	jsonrpc_response_free(&response);
	response.id = 37;
	EXPECT_EQ(jsonrpc_response_copy("invalid json", &response), NB_ERR_PROTOCOL);
	EXPECT_EQ(response.id, 37);
	EXPECT_EQ(response.result_json, nullptr);
	EXPECT_EQ(response.error_message, nullptr);
}

TEST(ExtInstallTest, InstallsTaggedMonorepoPackageWithBuild)
{
	if (test_cmd("git --version >/dev/null 2>&1") != 0)
		GTEST_SKIP() << "git not available";

	char tmpl[] = "/tmp/morph_ext_install_XXXXXX";
	char *root = mkdtemp(tmpl);
	ASSERT_NE(root, nullptr);
	std::string root_dir(root);
	std::string src_dir = root_dir + "/src";
	std::string base_dir = root_dir + "/base";
	std::string owner_dir = base_dir + "/owner";
	std::string bare_dir = owner_dir + "/repo.git";
	std::string pkg_dir = src_dir + "/packages/demo";
	std::string install_dir = root_dir + "/installed";
	std::string base_url = "file://" + base_dir;
	std::string build_marker = root_dir + "/build-ran";

	mkdir_p(pkg_dir);
	mkdir_p(owner_dir);
	write_text(pkg_dir + "/morph-ext.toml",
		   "name = \"demo-install\"\n"
		   "version = \"0.1.0\"\n"
		   "entry = \"bin/demo\"\n"
		   "fronts = [\"cli\"]\n"
		   "[build]\n"
		   "command = \"printf build-stdout; printf build-stderr >&2; "
		   "mkdir -p bin && cp run.sh bin/demo && chmod +x bin/demo && "
		   "printf built > '" + build_marker + "'\"\n");
	write_text(pkg_dir + "/run.sh", "#!/bin/sh\necho demo\n");
	std::string prebuilt_dir = src_dir + "/packages/prebuilt";
	mkdir_p(prebuilt_dir);
	write_text(prebuilt_dir + "/manifest.toml",
		"name='prebuilt-install'\nentry='run.sh'\nsandbox_capabilities=['network']\n"
		"allowed_paths=['~/Pictures']\nallowed_env=['EXT_TEST_TOKEN']\n"
		"allowed_mach_services=['com.example.service']\nmax_memory_mb=128\n"
		"max_cpu_seconds=10\nmax_open_files=32\n");
	write_text(prebuilt_dir + "/run.sh", "#!/bin/sh\necho prebuilt\n");
	ASSERT_EQ(chmod((prebuilt_dir + "/run.sh").c_str(), 0700), 0);

	ASSERT_EQ(test_cmd("git init " + src_dir + " >/dev/null"), 0);
	ASSERT_EQ(test_cmd("git -C " + src_dir +
			   " config user.email test@example.com"), 0);
	ASSERT_EQ(test_cmd("git -C " + src_dir +
			   " config user.name test"), 0);
	ASSERT_EQ(test_cmd("git -C " + src_dir + " add ."), 0);
	ASSERT_EQ(test_cmd("git -C " + src_dir +
			   " commit -m init >/dev/null"), 0);
	ASSERT_EQ(test_cmd("git -C " + src_dir + " tag v0.1.0"), 0);
	ASSERT_EQ(test_cmd("git clone --bare " + src_dir + " " + bare_dir +
			   " >/dev/null 2>&1"), 0);

	struct ext_install_options opts;
	memset(&opts, 0, sizeof(opts));
	opts.install_dir = install_dir.c_str();
	opts.github_base_url = base_url.c_str();
	struct InstallCallbacks {
		std::string output;
		int confirmations = 0;
		int confirmed = 1;
		int output_error = 0;
	} callbacks;
	opts.output = [](const char *bytes, size_t length, void *opaque) {
		auto *state = static_cast<InstallCallbacks *>(opaque);
		state->output.append(bytes, length);
		return state->output_error;
	};
	opts.confirm = [](const struct ext_manifest *manifest, void *opaque) {
		auto *state = static_cast<InstallCallbacks *>(opaque);
		EXPECT_NE(state->output.find("Declared capabilities:"), std::string::npos);
		if (!strcmp(manifest->name, "demo-install")) {
			EXPECT_NE(strstr(manifest->build_command, "cp run.sh"), nullptr);
		} else {
			EXPECT_STREQ(manifest->name, "prebuilt-install");
			EXPECT_EQ(manifest->build_command[0], '\0');
			EXPECT_NE(state->output.find("network"), std::string::npos);
			EXPECT_NE(state->output.find("~/Pictures"), std::string::npos);
			EXPECT_NE(state->output.find("EXT_TEST_TOKEN"), std::string::npos);
			EXPECT_NE(state->output.find("com.example.service"), std::string::npos);
			EXPECT_NE(state->output.find("Memory limit: 128 MiB"), std::string::npos);
			EXPECT_NE(state->output.find("CPU limit: 10 seconds"), std::string::npos);
			EXPECT_NE(state->output.find("Open file limit: 32"), std::string::npos);
		}

		state->confirmations++;
		return state->confirmed;
	};
	opts.user_data = &callbacks;

	struct ext_install_result res;
	testing::internal::CaptureStdout();
	testing::internal::CaptureStderr();
	int rc = ext_install_source(NULL, "github:owner/repo@v0.1.0//packages/demo", &opts, &res);
	std::string leaked_output = testing::internal::GetCapturedStdout();
	std::string leaked_errors = testing::internal::GetCapturedStderr();
	ASSERT_EQ(rc, 0);
	EXPECT_TRUE(leaked_output.empty()) << leaked_output;
	EXPECT_TRUE(leaked_errors.empty()) << leaked_errors;
	EXPECT_EQ(callbacks.confirmations, 1);
	EXPECT_NE(callbacks.output.find("Initialized empty Git repository"), std::string::npos);
	EXPECT_NE(callbacks.output.find("build-stdout"), std::string::npos);
	EXPECT_NE(callbacks.output.find("build-stderr"), std::string::npos);
	EXPECT_STREQ(res.name, "demo-install");
	EXPECT_EQ(strlen(res.resolved_ref), 40u);
	EXPECT_TRUE(nb_file_exists((install_dir + "/demo-install/bin/demo").c_str()));
	EXPECT_FALSE(nb_file_exists((install_dir + "/demo-install/.git").c_str()));
	ASSERT_TRUE(nb_file_exists(build_marker.c_str()));
	ASSERT_EQ(unlink(build_marker.c_str()), 0);

	callbacks.output.clear();
	callbacks.confirmed = 0;
	std::string declined_dir = root_dir + "/declined";
	opts.install_dir = declined_dir.c_str();
	EXPECT_EQ(ext_install_source(NULL, "github:owner/repo@v0.1.0//packages/demo", &opts, &res),
		  NB_ERR_CANCELLED);
	EXPECT_EQ(callbacks.confirmations, 2);
	EXPECT_EQ(callbacks.output.find("build-stdoutbuild-stderr"), std::string::npos);
	EXPECT_FALSE(nb_file_exists(build_marker.c_str()));
	EXPECT_FALSE(nb_file_exists(declined_dir.c_str()));

	callbacks.output_error = NB_ERR_IO;
	opts.yes = 1;
	EXPECT_EQ(ext_install_source(NULL, "github:owner/repo@v0.1.0//packages/demo", &opts, &res),
		  NB_ERR_IO);
	EXPECT_EQ(callbacks.confirmations, 2);
	EXPECT_FALSE(nb_file_exists(declined_dir.c_str()));

	callbacks.output_error = 0;
	opts.yes = 0;
	EXPECT_EQ(ext_install_source(NULL, "github:owner/repo@v0.1.0//packages/prebuilt",
		&opts, &res), NB_ERR_CANCELLED);
	EXPECT_EQ(callbacks.confirmations, 3);
	EXPECT_FALSE(nb_file_exists(declined_dir.c_str()));
	callbacks.confirmed = 1;
	ASSERT_EQ(ext_install_source(NULL, "github:owner/repo@v0.1.0//packages/prebuilt",
		&opts, &res), NB_OK);
	EXPECT_EQ(callbacks.confirmations, 4);
	EXPECT_TRUE(nb_file_exists((declined_dir + "/prebuilt-install/run.sh").c_str()));
	callbacks.output.clear();
	opts.yes = 1;
	std::string unattended_dir = root_dir + "/unattended";
	opts.install_dir = unattended_dir.c_str();
	ASSERT_EQ(ext_install_source(NULL, "github:owner/repo@v0.1.0//packages/prebuilt",
		&opts, &res), NB_OK);
	EXPECT_EQ(callbacks.confirmations, 4);
	EXPECT_NE(callbacks.output.find("Declared capabilities: network"), std::string::npos);
	EXPECT_TRUE(nb_file_exists((unattended_dir + "/prebuilt-install/run.sh").c_str()));

	ASSERT_EQ(test_cmd("rm -rf " + root_dir), 0);
}

TEST(ExtRuntimeTest, SharedLibraryBackendRejectsAnExistingEntrypoint)
{
	struct ext extension = {};
	extension.run = ext_test_native_run;
	EXPECT_EQ(ext_load_so(&extension, "/missing/library"), NB_ERR_EXISTS);
	EXPECT_EQ(extension.run, ext_test_native_run);
	EXPECT_EQ(extension.dl_handle, nullptr);
}


TEST(ExtManifestTest, OversizedFixedStringsAreRejectedWithoutMutatingTheOutput)
{
	const std::pair<const char *, size_t> fields[] = {
		{"name", 64}, {"version", 32}, {"description", 256}, {"author", 64},
		{"type", 16}, {"entry", 128}, {"hook", 32}, {"action_text", 512},
		{"build.command", 512},
	};
	for (const auto &field : fields) {
		SCOPED_TRACE(field.first);
		std::string input = std::string(field.first) + " = \"" +
			std::string(field.second, 'x') + "\"\n";
		struct ext_manifest manifest NB_CLEANUP(ext_manifest_cleanup) = {};
		strcpy(manifest.name, "unchanged");
		EXPECT_EQ(manifest_parse(nullptr, input.c_str(), &manifest), NB_ERR_TOO_BIG);
		EXPECT_STREQ(manifest.name, "unchanged");
		EXPECT_EQ(manifest.input_schema, nullptr);
	}
}

TEST(ExtManifestTest, Utf8BoundaryIsPreservedAndMalformedOrNulStringsAreRejected)
{
	std::string name;
	for (int i = 0; i < 21; i++)
		name += "中";
	struct ext_manifest manifest NB_CLEANUP(ext_manifest_cleanup) = {};
	std::string input = "name = \"" + name + "\"\n";
	ASSERT_EQ(manifest_parse(nullptr, input.c_str(), &manifest), 0);
	EXPECT_STREQ(manifest.name, name.c_str());
	ext_manifest_cleanup(&manifest);
	input = "name = \"" + name + "中\"\n";
	EXPECT_EQ(manifest_parse(nullptr, input.c_str(), &manifest), NB_ERR_TOO_BIG);
	input = "description = \"" + std::string(1, static_cast<char>(0xff)) + "\"\n";
	EXPECT_NE(manifest_parse(nullptr, input.c_str(), &manifest), 0);
	EXPECT_NE(manifest_parse(nullptr, "entry = \"safe\\u0000hidden\"\n", &manifest), 0);
	EXPECT_EQ(manifest.input_schema, nullptr);
}

TEST(ExtManifestTest, ResourceIntegersCannotWrapIntoDifferentLimits)
{
	for (const char *field : {"max_memory_mb", "max_cpu_seconds", "max_open_files",
				  "permissions"}) {
		SCOPED_TRACE(field);
		struct ext_manifest manifest NB_CLEANUP(ext_manifest_cleanup) = {};
		std::string input = std::string(field) + " = 4294967296\n";
		EXPECT_EQ(manifest_parse(nullptr, input.c_str(), &manifest), NB_ERR_RANGE);
		input = std::string(field) + " = -1\n";
		EXPECT_EQ(manifest_parse(nullptr, input.c_str(), &manifest), NB_ERR_RANGE);
	}
}

TEST(ExtManifestTest, ToolConcurrencyMetadataAndInstallationSummary)
{
	for (const char *type : {"exec", "so"}) {
		struct ext_manifest manifest NB_CLEANUP(ext_manifest_cleanup) = {};
		std::string toml = std::string("type = '") + type +
			"'\n[execution]\nconcurrency_group='gpu'\nmax_concurrency=2\n";
		ASSERT_EQ(manifest_parse(nullptr, toml.c_str(), &manifest), NB_OK);
		EXPECT_STREQ(manifest.concurrency.group, "gpu");
		EXPECT_EQ(manifest.concurrency.max_concurrency, 2);
		nb_buf summary NB_CLEANUP(nb_buf_cleanup) = {};
		ASSERT_EQ(manifest_install_summary(&manifest, &summary), NB_OK);
		EXPECT_NE(strstr(nb_buf_cstr(&summary), "Concurrency group: gpu"), nullptr);
		EXPECT_NE(strstr(nb_buf_cstr(&summary), "Tool concurrency limit: 2"), nullptr);
	}
}

TEST(ExtManifestTest, RejectsInvalidConcurrencyDeclarations)
{
	for (const char *text : {
		"execution = false", "purpose='guardrail'\n[execution]\nmax_concurrency=1",
		"[execution]\nconcurrency_group=''", "[execution]\nconcurrency_group='..'",
		"[execution]\nconcurrency_group='gpu/local'", "[execution]\nmax_concurrency=0",
		"[execution]\nmax_concurrency=1025", "[execution]\nmax_concurrency='1'",
		"[execution]\nmax_concurency=1"}) {
		SCOPED_TRACE(text);
		struct ext_manifest manifest NB_CLEANUP(ext_manifest_cleanup) = {};
		EXPECT_NE(manifest_parse(nullptr, text, &manifest), NB_OK);
	}
}

TEST(ExtManifestTest, HeartbeatRequiresExplicitExecMode)
{
	struct ext_manifest manifest NB_CLEANUP(ext_manifest_cleanup) = {};
	EXPECT_EQ(manifest_parse(nullptr,
		"type='so'\n[execution]\ntimeout_mode='heartbeat'\n", &manifest), NB_ERR_INVAL);
	EXPECT_EQ(manifest_parse(nullptr,
		"[execution]\nidle_timeout_seconds=1\n", &manifest), NB_ERR_INVAL);
	ASSERT_EQ(manifest_parse(nullptr,
		"type='exec'\n[execution]\ntimeout_mode='heartbeat'\n", &manifest), NB_OK);
	EXPECT_EQ(manifest.idle_timeout_seconds, 180);
	EXPECT_EQ(manifest.max_execution_seconds, 0);
}

TEST(ExtRuntimeTest, HeartbeatRenewsOnlyExplicitSignalsAndHonorsMaximum)
{
	char directory[] = "/tmp/morph_watch_XXXXXX";
	ASSERT_NE(mkdtemp(directory), nullptr);
	std::string path = std::string(directory) + "/run.sh";
	write_text(std::string(directory) + "/manifest.toml",
		"name='watch'\nentry='run.sh'\ntype='exec'\nfronts=['cli']\n"
		"sandbox_capabilities=['exec']\n[execution]\ntimeout_mode='heartbeat'\n"
		"idle_timeout_seconds=1\nmax_execution_seconds=0\n");
	for (int mode = 0; mode < 3; mode++) {
		std::string line = mode == 1 ? "running" : "morph:heartbeat running";
		write_text(path, "#!/bin/sh\nread request\nfor i in 1 2 3 4; do\n"
			"echo '" + line + "' >&2\nsleep 0.4\ndone\n"
			"echo '{\"jsonrpc\":\"2.0\",\"id\":1,\"result\":{\"ok\":true}}'\n");
		ASSERT_EQ(chmod(path.c_str(), 0700), 0);
		struct ext extension NB_CLEANUP(ext_unload) = {};
		ASSERT_EQ(ext_load(nullptr, &extension, directory), NB_OK);
		if (mode == 2)
			extension.manifest.max_execution_seconds = 1;

		char *result NB_CLEANUP(nb_charp_cleanup) = nullptr;
		EXPECT_EQ(ext_run(&extension, "{}", &result), mode ? NB_ERR_TIMEOUT : NB_OK)
			<< (result ? result : "");
	}

	unlink(path.c_str());
	unlink((std::string(directory) + "/manifest.toml").c_str());
	rmdir(directory);
}
