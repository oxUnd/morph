# Morph Web 维护手册

## 迁移工作区和历史会话

**迁移同一个工作区时，必须同步迁移会话的工作目录和已有的记忆项目绑定。**
对每个已绑定的会话，`sessions.workdir` 指定的有效工作目录必须与 `memory_scopes.project` 一致。
保留原来的 `session_id` 和 `owner`，包括已有绑定的子会话。

本节适用于每个 Web 用户都有独立 `core.db` 的部署。旧版共享数据库的升级另见源码中的
`src/sapi/fastcgi/README.md`。下文以本机服务迁到 `~/.morph/web/` 为例，实际路径以启动配置为准。

### 为什么能打开历史，却发不出消息

读取历史和启动新一轮对话走不同的流程。每轮开始时，`runtime_turn_scope_begin()` 调用
`preference_bind()` 核对会话、用户和工作目录。已有的非空项目路径与当前目录不一致，
或用户身份不匹配时，运行时会在请求模型前返回 `NB_ERR_NOT_PERMITTED`（`-39`）。
普通聊天和 Canvas 共用这一步。即使本轮没有主动检索记忆，也要先确定后续记忆写入的归属。

迁移后若出现 `none: operation not permitted`，先检查下方的用户映射和路径。
这个错误码也可能来自其他权限检查。不要通过放宽权限、跳过绑定或删除记忆来消除报错。

### 1. 记录目录与会话映射

| 位置 | 本机布局示例 | 迁移时核对 |
| --- | --- | --- |
| 服务工作目录 | `~/.morph/web/` | 启动脚本、配置、后端、前端资源、Canvas 中继、反向代理和套接字路径 |
| `MORPH_FCGI_DB` | `~/.morph/web/web.db` | Web 用户、会话映射、画布、素材登记。使用 PostgreSQL 时按实际 Web 库备份 |
| `MORPH_FCGI_RUNTIME_DIR` | `~/.morph/web/runtime/` | 每个 `<user-id>/core.db` 和 `<user-id>/workspace/`，包括上传文件 |
| `MORPH_FCGI_OUTPUT_DIR` | `~/.morph/web/output/` | 每个 `<user-id>/` 下的生成文件 |

从 Web 库的 `fcgi_web_sessions` 按浏览器中的 `session_id` 查到 `user_id` 和 `runtime_id`。
进入该用户的 `core.db`，用数值型 `runtime_id` 对应 `sessions.id` 和 `memory_scopes.session_id`。
不同用户的数值 ID 可能相同。还要检查各库中未单独出现在 Web 列表里的子会话。

记录每个用户工作区、输出目录的新旧绝对路径。把服务和工作区放在源码仓库外，避免继承仓库的
`AGENTS.md`。仅切换进程的当前目录不会更新历史会话里保存的路径。

### 2. 备份并在副本上迁移

1. 暂停新请求，确认正在运行的对话、Canvas 任务、后台任务和文件写入已结束，再停止旧服务。
2. 保留同一时间点的 Web 库、各用户核心库、工作区、输出、配置和配套版本的前后端文件。
   使用一致的 SQLite 备份，直接复制停服后的目录时要一起保留仍存在的 `-wal` 和 `-shm` 文件。
   保存用户权限和凭据配置，备份目录只允许维护账户访问。
3. 在副本上按下表更新。只匹配旧根目录本身或其路径分隔符下的子路径，保留用户目录和相对后缀。
   例如 `…/workspace/story` 应迁到新工作区的 `story` 子目录。遇到不属于预期旧根的路径，先查清来源。

| 每个用户核心库中的字段 | 处理方式 |
| --- | --- |
| `sessions.workdir` | 按映射更新会话实际工作目录。空值使用运行时回退目录，需核实迁移后的有效路径 |
| `memory_scopes.project` | 同步更新已有绑定，保持 `owner` 不变。没有绑定行的会话无需补造记录 |
| `code_checkpoints.workspace_root` | 更新属于本次搬迁的检查点根目录，保留相对文件名和原始文件内容。根目录不符会阻止代码回退 |
| `outputs.path` | 输出目录发生变化时更新相应文件的绝对路径，检查文件存在且仍属于原用户 |
| `memory_preferences.target` | 同一项目整体搬迁时，将该用户 `scope='project'` 且目标为旧项目路径的偏好及其历史版本迁至新目标。新目标已有记录时先核对冲突。保留个人和会话偏好 |

**正常迁移时**，先准备好新目录，保留库中的旧值，通过 Runtime 的 `session.update` 更新 `workdir`。
其存储实现 `runtime_store_session_update()` 在同一保存点内调用 `preference_rebind_project()`
并更新会话目录。批量离线维护应在 `src/persistence/orm/` 内通过模型接口按库事务执行。
会话更新只处理前两项，检查点、输出和项目偏好需要另行核查。单个会话切换到另一个项目时，
原项目的偏好应留在原项目。

**如果已经改了工作目录却漏迁记忆绑定**，先用备份确认旧路径、当前会话目录和原用户。
此时 `session.update` 会把新目录当作预期旧值，无法匹配遗留的绑定。应在维护事务中调用
`preference_rebind_project(db, session_id, expected_project, project)`，
将 `expected_project` 设为经核实的原绑定，`project` 设为新目录。若返回 `NB_ERR_STALE`，
回滚并重新检查实际绑定。该接口保留原用户，调用前仍须核实用户归属。

保留对话原文、记忆正文、工具记录和审计快照。不要全库替换路径。Web 素材登记使用
`fcgi_artifacts.relative_path`，保留相对路径。历史消息中写死的绝对链接要单独验证。
需要兼容旧链接时，可在本机代理中仅为文件读取接口 `files/meta`、`files/media`、
`files/content` 映射已知旧前缀，保留用户目录，并继续交给 FastCGI 做会话归属和路径检查。

Chat 的 `@` 列表还依赖 Web 库的 `fcgi_session_uploads`。迁移时保留会话、用户、
挂载点、相对路径和文件身份的对应关系。跨文件系统复制可能改变 `file_id`，旧记录
会被跳过。须先核实来源，再通过 ORM 更新对应关系，不能仅凭同名文件重新绑定。
旧会话的 `fcgi_web_sessions.uploads_before` 初始为空，打开候选列表和加载更早的文件时
分批补录，降到 0 后结束。仅补录有原始上传路径或匹配的分片上传回执、且能与用户消息
中明确附加的文件核对上的记录。旧记录无法确认时，仍可通过文件管理器手动选择。

### 3. 只读核对

以下示例在本机布局中逐个检查用户库。将 `runtime` 指向待检查的目录，迁移前后各执行一次。

```sh
runtime="$HOME/.morph/web/runtime"
for db in "$runtime"/*/core.db; do
    [ -f "$db" ] || continue
    printf '\n%s\n' "$db"
    sqlite3 -readonly -header -column "$db" <<'SQL'
SELECT m.owner, count(*) AS bound,
       sum(CASE WHEN s.id IS NULL OR m.project <> s.workdir THEN 1 ELSE 0 END) AS mismatches
FROM memory_scopes AS m LEFT JOIN sessions AS s ON s.id = m.session_id
WHERE m.project <> ''
GROUP BY m.owner;
SELECT m.session_id, s.workdir, m.project
FROM memory_scopes AS m LEFT JOIN sessions AS s ON s.id = m.session_id
WHERE m.project <> '' AND (s.id IS NULL OR m.project <> s.workdir);
SQL
done
```

逐库核对 `owner` 与用户目录、Web 用户一致。工作目录为显式路径时，`mismatches` 应为 0，
第二个查询应无结果。遇到空工作目录时，按实际回退目录复核。没有输出时先确认找到了正确的库。
两个字段同时指向旧路径也能通过相等性检查，因此还要逐项确认新根目录、文件清单和迁移前后的记录数。

### 4. 切换、验收与回滚

- 更新启动目录、环境变量、代理和中继配置。每套数据只启动一个 FastCGI 进程。
  核对原服务地址、`GET /api/health`、实际提供的前端资源和后端版本。
- **用迁移前已有记忆绑定的会话完成一次新对话**，确认回复已保存，刷新后仍能看到。
  HTTP 202 只代表请求已受理。核对 `runtime_turns.status` 为 `completed`，
  `execution_rc` 和 `persistence_rc` 均为 0。只读历史、新建会话或健康检查均无法覆盖这一步。
- 在隔离副本上用本地模拟模型复测旧会话的记忆读写、跨用户隔离和 Canvas 重试。
  核对生成数量、卡片版本、历史附件与视频预览。检查旧检查点能读取且根目录正确。
  避免在正式会话里重复生成、回退文件或写入测试偏好。
- 如果验收失败，停止新实例，保留失败现场及切换后的新增数据。恢复同一备份中的数据库、
  文件、配套程序和原路径配置，再启动旧实例复验。切换后如有新写入，先核对并保全差异。

### 故障记录（2026-12-17）

将本机服务从仓库的 `.morph/web-preview/` 迁至 `~/.morph/web/` 时，两个用户的
56 个旧会话保留了原记忆项目路径。健康检查和画布预览正常，旧会话发消息和重试 Canvas
都返回 `-39`。上述只读检查在修复前查出 56 条不一致，补迁后为 0。
在原会话的隔离副本上，普通消息和 14 步 Canvas 重试均成功完成，模拟服务收到
13 次生图请求和 1 次视频请求。
