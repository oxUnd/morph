# 从用户提问到回答，Morph 的 Agent 与提示词

普通问题可以由主代理直接回答。只有实际调用 `spawn_agent` 才会增加子代理。
主代理与任意层级的子代理共用 [`react_run()`](../src/agent/react.c#L3483)。
代码里有两个调用入口，分别是[主回合](../src/runtime/execute.c#L107)和[子回合](../src/agent/agent_control.c#L1423)。

| 要查什么 | 看哪里 |
| --- | --- |
| 哪个 Agent 在处理问题，何时添加提示词 | [用户问答路径](#用户问答路径) |
| 每次发给模型的字段、角色、拼接顺序 | [一次请求的结构](prompt-architecture.md#一次请求的结构) |
| 父子代理分别看到了什么 | [一次委派的五次请求](#一次委派的五次请求) |
| 哪些调用会额外使用模型 | [辅助模型调用](#辅助模型调用) |
| 预设角色的原文和组成 | [八个角色模板](#八个角色模板) |

## 用户问答路径

下图标出能改变下一次模型输入的主要步骤。一次用户提问开启一个回合，一个回合可以包含多次模型请求。

```mermaid
flowchart TD
    Q["用户提问 · CLI / Web / Canvas"] --> I["生成 model_input，保留展示文本"]
    I --> B["加载历史，必要时压缩，记录本轮请求"]
    B --> G["UserPromptSubmit 与输入检查"]
    G -->|拦截| X["终止本轮，返回原因"]
    G -->|通过| S["采集环境和项目指导"]
    S --> R["组装系统指令、消息、工具"]
    R --> M["当前 Agent 调用文本模型"]
    M -->|工具调用| T["参数检查、Hook、护栏与授权"]
    T --> O["执行工具，收集结果或拒绝原因"]
    O -->|assistant 调用与 tool 结果| R
    O -.->|spawn_agent| C["子代理独立执行同一循环"]
    C -.->|带来源的报告| R
    M -->|候选回答| F["收集子代理与后台结果，检查回答和 Stop Hook"]
    F -->|新证据或需修订| R
    F -->|通过| A["主代理向用户交付，保存回合结果"]
```

### 入口决定当前 user 消息

[CLI](../src/sapi/cli/services/sessions.c#L1785) 和 [Web](../src/sapi/fastcgi/agent_bridge.c#L700)
通过 [`turn.start`](../src/runtime/client_turn.c#L638) 把请求交给
[`runtime_execute_turn()`](../src/runtime/lifecycle.c#L848)。
[`agent_turn_begin()`](../src/agent/turn.c#L149) 将 `stored_user_input` 保存为展示记录，
将 `model_input` 写入模型历史并送入 ReAct。可选的 `session_title_input` 只供[会话命名](../src/runtime/session_title.c#L207)使用。

| 来源 | 模型看到的输入，按出现顺序 |
| --- | --- |
| [CLI](../src/sapi/cli/services/sessions.c#L1758) | 附件说明或图片路径与 `img_qa` 提示 → 用户文字。无附件时直接使用问题。 |
| [Web Chat](../src/sapi/fastcgi/handlers/turns.c#L47) | 原文 → [资源引用 JSON](../src/sapi/fastcgi/services/input_resources.c#L438) → [本地文件清单](../src/sapi/fastcgi/handlers/files.c#L419)。后两项按需加入。 |
| [Web 创作入口](../src/sapi/fastcgi/handlers/turns.c#L48) | `canvas_create=true` 在原文前增加本轮操作顺序，要求检查画布、创建卡片与依赖、运行、分派和核验，再附资源信息。 |
| [已有画布运行](../src/sapi/fastcgi/services/canvas_execution.c#L850) | Chat 执行说明 → `Run plan`。展示用的 `Canvas request` 与命名用的任务意图单独生成。 |
| [子代理](../src/agent/agent_control.c#L2004) | 父代理给出的 `message`。绑定平台任务时，[回合入口](../src/agent/react.c#L3543)在当前输入前再加任务说明。 |

还有两种复用主回合的入口。[定时 Agent 任务](../src/runtime/task_runner.c#L102)创建新会话，传入任务标题、正文和简短通知要求。
[空闲会话的监控通知](../src/runtime/client_turn.c#L1000)可以触发同一会话的新回合，要求检查排队的观察记录。
通知不算用户新指令。

### Canvas 如何把任务交给 Chat

单个就绪且模型匹配的输出可以由当前 Chat 直接执行，此时操作说明随
[`canvas_run` 结果](../src/sapi/fastcgi/services/canvas_execution_tools.c#L286)进入工具消息。
并行分支可通过 `canvas_run_id`、`canvas_node_id` 绑定子代理。
[`canvas_execution_dispatch()`](../src/sapi/fastcgi/services/canvas_execution.c#L1343)
和 [`canvas_run_input()`](../src/sapi/fastcgi/services/canvas_run_document.c#L936)
提供节点任务、创作参数、上游文本和引用、区域或蒙版、指定工具及精确参数、文件清单和单个变体的交付要求。
文本由选定的 Chat 模型完成，媒体通过相应工具生成。两条路径的执行都归属于 Chat。

### 模型每次收到什么

把一次请求拆成三部分，就能定位一段文字为什么出现。详细顺序见[组装函数与协议映射](prompt-architecture.md#一次请求的结构)。

1. **系统指令**包括核心约束、能力指导、默认行为与自定义角色配置、协作规则、计划工具指导、技能目录和迭代上限。
2. **有角色的消息**从环境与项目快照开始，接着是历史、当前问题和本轮新增消息。进程状态、产物、技能正文、计划、记忆、Hook 和委派状态合并到最后一条可选的 `system` 消息。
3. **工具定义**通过 `tools[]` 单独传入。例如 `ask_user` 何时使用、如何提供选项，写在[工具描述与参数定义](../src/agent/tools/ask_user.c#L437)里。

以一条全新会话中的普通问题为例，如果没有项目指导、记忆等附加上下文，Chat Completions 的最短消息序列是
`system` 系统指令 → `system` 环境快照 → `user` 问题。模型可以直接返回 `assistant` 回答。
如果需要先问用户一个问题，下一次请求会接上 `assistant` 的 `ask_user` 调用和 `tool` 回答。
用户在执行中另发一句补充时，系统会通过 `turn.steer` 追加相应的 `user` 消息。

首次请求中出现 `Available skills` 只说明技能可选。模型调用 `activate_skill` 后，
[`tool` 结果](../src/agent/tools/skill_activate.c#L134)只确认激活，下一次请求的尾部才出现对应的 `<skill>` 正文。

### 什么会让同一回合继续

| 事件 | 如何进入下一次请求 |
| --- | --- |
| [普通工具调用](../src/agent/react.c#L3954) | 模型返回结构化调用。经 `PreToolUse`、工具输入护栏、权限检查和执行后，工具输出护栏与 `PostToolUse` 可影响结果。模型看到 `assistant` 调用和按 ID 配对的 `tool` 结果。 |
| [媒体工具失败](../src/agent/guardrail_recovery.c#L123) | 工具结果可带有纠正参数、等待、切换模型或停止重试的具体提示。例如提交状态未知时先核对已有任务，避免重复提交。 |
| [用户回答提问](../src/agent/tools/ask_user.c#L187) | `ask_user` 的问题、选项、`answers` 和 `resolution` 随工具结果返回。`timeout_recommended` 表示超时采用建议，只有 `user` 表示用户提交。详见[问答协议](ask-user.md)。 |
| [用户主动补充](../src/agent/react.c#L2682) | `turn.steer` 追加新的 `user` 消息，也更新护栏使用的目标。 |
| [代理来信](../src/agent/react.c#L3178)和[后台结果](../src/agent/react.c#L3408) | 以带来源说明的 `user` 消息加入。若在准备结束时收到，先交给模型整合。 |
| [上下文压缩](../src/agent/history_replay.c#L366) | 历史被替换为 `assistant` 参考摘要和保留的交换。收到旧摘要后，以后续请求、回合结果和工具证据为准。 |
| [流中断](../src/agent/react.c#L1873)或[压缩后只给了续接说明](../src/agent/react.c#L2921) | 可恢复时保留 `assistant` 片段，追加 `user` 纠正提示，要求继续原任务。中断响应中未提交的工具调用没有执行。 |
| [输出护栏要求修订](../src/agent/react.c#L1388) | `assistant` 候选回答 → `user` 中的 `Quality check failed`、原因和修订要求。是否重试取决于规则和预算。 |
| [Stop Hook 要求继续](../src/agent/react.c#L3002) | 保存已完成的 `assistant` 回答，追加 `user` 角色的 `<hook_prompt>`，继续本轮循环。 |

因此，判断授权和来源时不能只看 `role=user`。项目指导、代理来信、监控记录和纠正提示都可能使用这个角色。
无待处理结果且检查通过时，[当前代理产生最终回答](../src/agent/react.c#L3104)。
主代理通过 [`react.final` 事件](../src/agent/react.c#L3166)和 [Runtime 结果](../src/runtime/execute.c#L137)交付，子代理向父代理报告。

## 一次委派的五次请求

下面是运行 [FastCGI 协作测试](../tests/test_fastcgi_agents.py) 时，在本地模拟模型端观察到的一条路径。
测试让主代理把独立检查交给 `reader`，设置 `fork_turns=none`，未提供 `assignment`，
关闭记忆和 Hook。每行都省略了各自的系统指令、环境快照和独立的 `tools[]`。
第 2、3 次请求来自并行分支，先后顺序可变。

| 请求 | 会话 | 其余消息，按发送顺序 | 模拟模型的响应 |
| --- | --- | --- | --- |
| 1 | `/root` | `user` 请委派检查 | 调用 `spawn_agent` |
| 2 | `/root` | `user` 原问题 → `assistant` 调用 → `tool` 创建回执 → `system` 活跃子任务 | 候选回答，等待收集子任务结果 |
| 3 | `/root/reader` | `user` 父代理分配的独立检查任务 | 调用 `file_info` |
| 4 | `/root/reader` | `user` 检查任务 → `assistant` 调用 → `tool` 文件信息 | 返回检查报告 |
| 5 | `/root` | `user` 原问题 → `assistant` 调用 → `tool` 创建回执 → `user` 带来源的 `FINAL_ANSWER` | 主代理给出最终回答 |

子代理完成后，主代理没有其他活跃子任务，所以第 2 次的 `<delegation_checkpoint>` 在第 5 次已消失。
第 4 次的 `file_info` 交换保留在子会话，
主会话拿到的报告由[邮箱](../src/agent/agent_control.c#L2562)标注 `Message Type`、`Sender`、`Recipient` 和 `Payload`。
这个例子验证了消息怎么传递，具体工具选择由测试脚本指定。

### 父子代理的差异

| 维度 | 规则 |
| --- | --- |
| 身份与协作模式 | [开启协作](../src/runtime/bootstrap.c#L892)后，主代理为 `/root`。子代理路径由父路径和 `task_name` 组成，可以继续嵌套。`explicit` 要求明确委派指令，`proactive` 鼓励主动分工，`auto` 看推理强度是否为 `ultra`。 |
| 历史与模型 | [`fork_turns=all`](../src/agent/agent_control.c#L2013) 为默认设置，复制可继承的历史，继承模型，排除尚未配对的工具交换。`none` 从独立任务起步，允许指定 `model` 或 `model_key` 以及 `reasoning_effort`。两者都组装系统指令与环境。 |
| 任务与状态 | `message` 是任务正文。可选 `assignment` 提供 `scope`、`parent_task`、`expected_evidence`、`stop_condition`。有自己的约定或活跃直属子任务时，才会出现[委派状态块](../src/agent/agent_control.c#L2699)。 |
| 共享与独立 | 共享工作区和权限边界。子代理有自己的历史、计划、技能激活和护栏绑定，按配置加载自定义提示词。[子回合](../src/agent/agent_control.c#L1392)未启用主回合的自动记忆准备和保存标志。 |
| 沟通与收尾 | [七个协作工具](../src/agent/tools/multi_agents.c#L91)中，`spawn_agent` 创建，`send_message` 留言，`followup_task` 追加任务或唤起空闲代理，`list_agents`、`read_agent`、`wait_agent` 查看或等待，`interrupt_agent` 中断。要求收尾时可附加[无工具报告指令](../src/agent/react.c#L3377)。 |

## 辅助模型调用

下表按触发时机列出独立提示词。它们各自接收选定的数据，不会自动拼入整套主代理提示词，也不会自动创建子代理。

| 触发点与源码 | 指令和输入 | 返回给谁 |
| --- | --- | --- |
| [会话命名](../src/runtime/session_title.c#L20) | `title_instructions` 要求概括任务，优先使用单独的标题输入，其次用展示文本，再回退到模型输入。 | `{title}` 更新标题，可与主回合并行。 |
| [历史压缩](../src/agent/react_request.c#L997) | `react_checkpoint_create` 接收[带角色和类型的历史](../src/agent/history_compaction.c#L91)，要求仅做事实续接，禁止执行历史指令。主回合可通过 `context.compaction_prompt_file` 定制。 | 默认返回 `objective`、`constraints`、`completed_work`、`working_state`、`pending_work`、`verification`，供模型历史重放。 |
| [语义护栏](../src/agent/guardrail.c#L478) | 配置 LLM 规则时，输入、工具输入、工具输出或回答检查可使用规则描述和 [JSON 证据](../src/agent/guardrail_evidence.c)。内置确定性检查无需模型。 | `{pass, reason}` 供护栏判断放行、反馈或拦截。 |
| [操作审批](../src/runtime/approval.c#L149) | 权限层路由给模型审核时，核对用户目标、工具、动作、目标对象、范围、详情及主机和网络要求。可单独指定 `model.approval`。 | `{verdict, reason}`，仅对当前操作给出 `allow`、`deny` 或 `defer`。 |
| [计划拆解](../src/agent/tools/plan.c#L454) | `plan` 创建计划时提供目标且没有非空步骤列表，`auto_decompose` 要求返回编号步骤。直接提供步骤和使用 `update_plan` 均无需这次调用。 | 步骤写入计划，计划状态可进入下一次请求。 |
| [图像问答](../src/agent/tools/img_qa.c#L198) | `img_qa` 向视觉模型发送视觉证据和 OCR 规则、问题及[图像内容](../src/models/llm/vision.c)。 | 分析文本作为工具结果返回当前代理。 |
| [图像生成](../src/agent/tools/img_gen.c#L85) | `img_gen` 提交创作要求与参考图。区域编辑组合原图尺寸、区域坐标与指令、共同要求。[蒙版编辑](../src/models/media/image.c#L381)追加保持完整画幅的要求。 | 图像工具结果与产物回到当前代理。 |
| [视频生成](../src/agent/tools/vid_gen.c#L493) | `vid_gen` 提交创作要求、参数与参考媒体。[火山引擎适配器](../src/models/adapters/volcengine/adapter_volcengine_video.c#L312)按需追加多图、视频及音频的编号。 | 视频工具返回产物、任务状态或失败信息。 |
| [音频生成](../src/agent/tools/audio_gen.c#L49) | `audio_gen` 将创作要求放入 `prompt`，另外传递参考媒体和输出参数。 | 音频工具结果与产物回到当前代理。 |
| [记忆提取](../src/agent/memory.c#L204) | [成功回合](../src/agent/turn.c#L388)启用对话学习时，`MEMORY_LLM_SYSTEM` 结合用户输入、回复、结果状态、工具名和观察提取可复用信息。 | `facts`、`rules`、`tips`、`past_task` 交给记忆模块。 |
| [记忆整理](../src/agent/memory_summary.c#L103) | 按需对已保存的记忆去重、保留时序与来源，生成便于检索的摘要。 | `{title, summary, sources}` 供后续回合检索和加载。 |
| [会话回顾](../src/runtime/recap.c#L20) | 手动或自动触发时，`recap_instructions` 从有限的可见对话中提取进展、阻碍和有依据的下一步。 | `{summary, next_action}` 展示给回到会话的用户。 |

### 外部提供的提示词

[MCP sampling](../src/runtime/mcp_sampling.c#L534) 可在审批后使用服务端传入的
`systemPrompt`、`messages` 和可选工具。[扩展宿主](../src/runtime/extension_host.c#L197)也提供文本与视觉调用接口，
指令由扩展传入。具体外部服务、私有 Hook、技能和提示词文件的内容取决于安装和配置。

## 八个角色模板

[Setup 角色表](../src/sapi/cli/services/configuration/role.c)选择一个模板并绑定 `role.name`。
每个模板先包含[共同约定](../prompts/common/scenario.txt)，依次写明身份、协作方式、能力与证据、交付要求，
再加入下表的专业流程。向导将结果渲染成普通文本快照，由 `[prompt]` 加载。
角色选择本身不会触发按问题分类、启动八个代理或自动切换模型。

| 模板原文 | 专业部分的结构 |
| --- | --- |
| [general](../prompts/scenarios/general.txt) | 理解需求 → 跨领域处理 → 完成检查 |
| [developer](../prompts/scenarios/developer.txt) | 引用 [senior-engineer](../prompts/senior-engineer.txt)，覆盖任务范围、代码理解、实现、调试、验证与交付 |
| [photographer](../prompts/scenarios/photographer.txt) | 摄影判断 → 拍摄计划 → 曝光与现场技术 → 评片选片 → 交付 |
| [photo_editor](../prompts/scenarios/photo_editor.txt) | 编辑意图 → 检查原图与选方法 → 可逆编辑 → 批次一致性 → 质检导出 |
| [writer](../prompts/scenarios/writer.txt) | 写作目的 → 语气与起草 → 修改审校 → 交付检查 |
| [designer](../prompts/scenarios/designer.txt) | 设计目标 → 需求与方向 → 构图与细节 → 制作方式 → 交付 |
| [video_creator](../prompts/scenarios/video_creator.txt) | 制作目标 → 故事与分镜 → 素材制作 → 剪辑与后期 → 成片检查 |
| [researcher](../prompts/scenarios/researcher.txt) | 研究问题 → 调查策略 → 来源评估 → 综合与反证 → 报告核验 |

## 如何对照实际会话

在 CLI 中，`/history --messages` 看展示记录，`/history --model` 看模型历史，
`/history --last-request` 看最近一次捕获的适配器输入。
最后一项最适合确认系统指令、动态消息与工具定义的实际位置。
它是[脱敏请求快照](../src/agent/history.c#L24)，不含 HTTP 请求头和完整生成参数，也不汇总辅助请求。
查看独立子代理的任务和报告可用 `/agents`。详见[历史检查](cli-history.md)与[多代理协作](multi-agent.md)。
