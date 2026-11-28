#include <chrono>
#include <cassert>
#include "storygraph/context_compiler.hpp"
#include "storygraph/exporter.hpp"
#include "storygraph/git_manager.hpp"
#include "storygraph/json_lite.hpp"
#include "storygraph/project_store.hpp"
#include "storygraph/utf8_path.hpp"

#include <algorithm>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>

using namespace storygraph;

#define SG_CHECK(cond)                                                                         \
    do {                                                                                       \
        if (!(cond)) {                                                                         \
            std::cerr << "[FAIL] " << __FILE__ << ":" << __LINE__ << " (" << #cond << ")\n";   \
            std::exit(1);                                                                      \
        }                                                                                      \
    } while (false)

int main() {
    NovelProject proj;
    proj.project_id = "demo_001";
    proj.title = "雾港编年史";
    proj.author = "独立作者";
    proj.global_style_prompt = "冷峻克制的奇幻悬疑文风，第三人称限知视角。";

    // 1. 人物与关系链
    Character c1{"char_lin", "林砚", "主角/调查员", "前制图师，随身携带一枚裂纹黄铜罗盘。", "#10B981", {100, 120}};
    Character c2{"char_su", "苏衡", "线人/旧友", "雾港码头的钟表匠，知晓十年前沉船真相。", "#38BDF8", {380, 120}};
    proj.characters[c1.id] = c1;
    proj.characters[c2.id] = c2;
    proj.edges["rel_1"] = {"rel_1", EdgeDomain::CharacterRel, "char_lin", "char_su", "旧友/互相试探", "#F472B6", false, {60, -20}, {-60, 20}};
    // 故意添加一条引用已删除人物的关系边，验证编译期不会抛出 out_of_range
    proj.edges["rel_dangling"] = {"rel_dangling", EdgeDomain::CharacterRel, "char_lin", "char_missing", "悬空关系", "#EF4444", true, {0, 0}, {0, 0}};

    // 2. 地点与 2D 版图坐标
    Location l1{"loc_dock", "旧雾港三号码头", "", "终年被海雾笼罩的废弃货运码头。", {120.0, 240.0}, 85.0, "#F59E0B"};
    Location l2{"loc_tower", "白岩灯塔", "", "海岬尽头的古老灯塔，地下藏着航海日志。", {460.0, 150.0}, 70.0, "#60A5FA"};
    proj.locations[l1.id] = l1;
    proj.locations[l2.id] = l2;
    proj.edges["route_1"] = {"route_1", EdgeDomain::LocationRoute, "loc_dock", "loc_tower", "退潮礁石小道（步行40分钟）", "#F59E0B", false, {50, -40}, {-50, 40}};

    // 3. 嵌套故事块（章 -> 子块 -> 孙块）与多色自由连线
    StoryBlock ch1;
    ch1.id = "blk_ch1";
    ch1.title = "第一章：雾夜来信";
    ch1.summary = "林砚在旧雾港收到无名信，决定夜探三号码头。";
    ch1.children_ids = {"blk_s1", "blk_s2"};
    ch1.timeline_label = "新历302年·霜降夜";
    ch1.timeline_order = 10;
    ch1.order_index = 1;

    StoryBlock s1;
    s1.id = "blk_s1";
    s1.parent_id = "blk_ch1";
    s1.title = "1.1 码头暗号";
    s1.content = "海雾湿冷，苏衡敲了三下铜表盖，低声说出『白岩底下有第二艘船』，随后把半张焦黑船票塞进林砚袖口。";
    s1.summary = "苏衡在三号码头交给林砚半张焦黑船票，暗示白岩灯塔下藏着第二艘沉船。";
    s1.character_ids = {"char_lin", "char_su"};
    s1.location_id = "loc_dock";
    s1.timeline_label = "新历302年·霜降夜 22:00";
    s1.timeline_order = 11;

    StoryBlock s2;
    s2.id = "blk_s2";
    s2.parent_id = "blk_ch1";
    s2.title = "1.2 灯塔对峙";
    s2.prompt = "承接码头线索，林砚沿礁石小道抵达白岩灯塔。请重点呼应 @blk_s1:full 中的焦黑船票和 @1.1 码头暗号:原文，不可遗漏。";
    s2.character_ids = {"char_lin", "char_su"};
    s2.location_id = "loc_tower";
    s2.timeline_label = "新历302年·霜降夜 23:10";
    s2.timeline_order = 12;

    proj.blocks[ch1.id] = ch1;
    proj.blocks[s1.id] = s1;
    proj.blocks[s2.id] = s2;

    // 故事线连线（带悬停线名和颜色）+ 故意添加一条反向环路测试防环
    proj.edges["story_1"] = {"story_1", EdgeDomain::StoryLine, "blk_s1", "blk_s2", "主线·沉船追查", "#38BDF8", true, {90, 0}, {-90, 0}};
    proj.edges["story_cycle"] = {"story_cycle", EdgeDomain::StoryLine, "blk_s2", "blk_s1", "测试回环", "#EF4444", true, {0, 80}, {0, 80}};

    // 测试 1：上下文编译器（上游简述 + @blk_s1:full & @带空格标题:原文 拉取 + 防环 + 人物关系安全 + 地点版图 + 前缀拆分）
    auto ctx = ContextCompiler::compile_for_block(proj, "blk_s2");
    SG_CHECK(ctx.upstream_summary_ids.size() == 1 && ctx.upstream_summary_ids[0] == "blk_s1");
    SG_CHECK(ctx.full_detail_ids.size() == 1 && ctx.full_detail_ids[0] == "blk_s1");
    SG_CHECK(ctx.tail_excerpt_block_id.empty()); // blk_s1 已被 @full 全量注入，不应重复抽取末尾片段
    SG_CHECK(!ctx.cacheable_context.empty() && !ctx.dynamic_user_prompt.empty());
    SG_CHECK(ctx.user_prompt.find("半张焦黑船票") != std::string::npos);
    SG_CHECK(ctx.user_prompt.find("旧友/互相试探") != std::string::npos);
    SG_CHECK(ctx.user_prompt.find("退潮礁石小道") != std::string::npos);
    SG_CHECK(ctx.estimated_tokens > 50);

    // 测试 1b：紧邻前文末尾自动衔接 + UTF-8 中文完整性
    {
        NovelProject p_tail = proj;
        p_tail.blocks["blk_s2"].prompt = "继续写两人在灯塔底部的试探对话。";
        CompileOptions tail_opts;
        tail_opts.upstream_tail_chars = 14;
        tail_opts.max_context_tokens = 12000;
        auto ctx_tail = ContextCompiler::compile_for_block(p_tail, "blk_s2", tail_opts);
        SG_CHECK(ctx_tail.tail_excerpt_block_id == "blk_s1");
        SG_CHECK(ctx_tail.tail_excerpt_chars == 14);
        SG_CHECK(ContextCompiler::is_valid_utf8(ctx_tail.dynamic_user_prompt));
        SG_CHECK(ctx_tail.dynamic_user_prompt.find("紧邻前文末尾衔接") != std::string::npos);
        SG_CHECK(ctx_tail.cacheable_context.find("紧邻前文末尾衔接") == std::string::npos);
    }

    // 测试 1c：30 块链条下的 max_context_tokens 真实裁剪（保留最近上游，淘汰最远历史）
    {
        NovelProject p_chain;
        p_chain.project_id = "chain_test";
        p_chain.title = "长链压力测试";
        for (int i = 1; i <= 30; ++i) {
            StoryBlock b;
            b.id = "cblk_" + std::to_string(i);
            b.title = "第" + std::to_string(i) + "幕";
            b.summary = "这是第" + std::to_string(i) + "幕的核心剧情发展记录，包含角色移动、关键线索披露以及悬念推进。";
            b.content = "正文片段：夜色深沉，主角独自穿过漫长的石阶长廊，手中火把微微摇曳，远方钟声敲响。";
            b.timeline_order = i * 10;
            if (i == 30) b.prompt = "完成第30幕高潮收束。";
            p_chain.blocks[b.id] = b;
            if (i > 1) {
                p_chain.edges["ce_" + std::to_string(i)] = {
                    "ce_" + std::to_string(i),
                    EdgeDomain::StoryLine,
                    "cblk_" + std::to_string(i - 1),
                    "cblk_" + std::to_string(i),
                    "主线",
                    "#38BDF8",
                    true,
                    {60, 0},
                    {-60, 0},
                };
            }
        }
        CompileOptions tight;
        tight.max_upstream_depth = 30;
        tight.max_context_tokens = 520;
        tight.upstream_tail_chars = 60;
        auto ctx_tight = ContextCompiler::compile_for_block(p_chain, "cblk_30", tight);
        SG_CHECK(ctx_tight.truncated);
        SG_CHECK(!ctx_tight.dropped_upstream_ids.empty());
        SG_CHECK(ctx_tight.estimated_tokens <= tight.max_context_tokens);
        SG_CHECK(ContextCompiler::is_valid_utf8(ctx_tight.user_prompt));
        SG_CHECK(std::find(ctx_tight.upstream_summary_ids.begin(), ctx_tight.upstream_summary_ids.end(), "cblk_29") !=
                 ctx_tight.upstream_summary_ids.end());
        SG_CHECK(std::find(ctx_tight.dropped_upstream_ids.begin(), ctx_tight.dropped_upstream_ids.end(), "cblk_1") !=
                 ctx_tight.dropped_upstream_ids.end());
    }

    std::string chat_ctx = ContextCompiler::build_chat_context(proj, "blk_s2");
    SG_CHECK(chat_ctx.find("雾港编年史") != std::string::npos);
    SG_CHECK(chat_ctx.find("blk_s2") != std::string::npos);
    SG_CHECK(chat_ctx.find("白岩灯塔") != std::string::npos);

    // 测试 1d：220 块超大工程下的 build_chat_context 预算控制（防止随篇幅线性爆炸）
    {
        NovelProject huge;
        huge.project_id = "huge_chat";
        huge.title = "百万字大长篇";
        for (int i = 1; i <= 220; ++i) {
            StoryBlock b;
            b.id = "hb_" + std::to_string(i);
            b.title = "第" + std::to_string(i) + "章";
            b.summary = "大量角色出场与支线推进，主角在这一章完成新的调查与地图移动，并留下新的悬念。";
            b.timeline_order = i;
            huge.blocks[b.id] = b;
            if (i > 1) {
                huge.edges["he_" + std::to_string(i)] = {
                    "he_" + std::to_string(i),
                    EdgeDomain::StoryLine,
                    "hb_" + std::to_string(i - 1),
                    "hb_" + std::to_string(i),
                    "主线",
                    "#38BDF8",
                    true,
                    {60, 0},
                    {-60, 0},
                };
            }
        }
        std::string bounded_chat = ContextCompiler::build_chat_context(huge, "hb_120", 4000);
        SG_CHECK(ContextCompiler::estimate_tokens(bounded_chat) <= 4000);
        SG_CHECK(bounded_chat.find("hb_120") != std::string::npos);
        SG_CHECK(bounded_chat.find("hb_119") != std::string::npos);
        SG_CHECK(bounded_chat.find("已按上下文预算省略") != std::string::npos);
    }

    // 测试 1e：划词局部改写上下文构建
    {
        auto rw = ContextCompiler::build_rewrite_prompt(
            proj,
            "blk_s2",
            "礁石冰冷，林砚一步步踏上灯塔石阶。",
            "门轴发出刺耳声响，一个黑影站在门口。",
            "海风卷着咸味灌入走廊。",
            "expand",
            "增强压迫感");
        SG_CHECK(rw.system_prompt.find("只") != std::string::npos || rw.system_prompt.find("只能输出") != std::string::npos);
        SG_CHECK(rw.dynamic_user_prompt.find("门轴发出刺耳声响") != std::string::npos);
        SG_CHECK(rw.dynamic_user_prompt.find("深度扩写") != std::string::npos);
        SG_CHECK(rw.dynamic_user_prompt.find("增强压迫感") != std::string::npos);
    }

    // 测试 2：人物线 / 地点线 / 时间线回溯
    auto char_trace = ContextCompiler::trace_by_character(proj, "char_lin");
    SG_CHECK(char_trace.size() == 2 && char_trace[0].block_id == "blk_s1" && char_trace[1].block_id == "blk_s2");
    auto loc_trace = ContextCompiler::trace_by_location(proj, "loc_tower");
    SG_CHECK(loc_trace.size() == 1 && loc_trace[0].block_id == "blk_s2");
    auto time_trace = ContextCompiler::trace_by_timeline(proj, 10, 12);
    SG_CHECK(time_trace.size() == 3);

    // 测试 3：中文工作区路径的分文件保存、陈旧文件清理、重新加载 + 中文 Git 快照与多结局分支
    auto tmp_dir = std::filesystem::temp_directory_path() / path_from_utf8("storygraph_单元测试_中文工作区");
    std::filesystem::remove_all(tmp_dir);
    std::string err;
    SG_CHECK(ProjectStore::save(proj, tmp_dir, &err));

    // 删除 s2 后再次保存，验证 blocks/blk_s2.json 已被自动清理
    NovelProject trimmed = proj;
    trimmed.blocks.erase("blk_s2");
    SG_CHECK(ProjectStore::save(trimmed, tmp_dir, &err));
    SG_CHECK(!std::filesystem::exists(tmp_dir / "blocks" / "blk_s2.json"));
    // 再恢复保存完整版
    SG_CHECK(ProjectStore::save(proj, tmp_dir, &err));

    NovelProject loaded;
    SG_CHECK(ProjectStore::load(tmp_dir, loaded, &err));
    SG_CHECK(loaded.title == proj.title);
    SG_CHECK(loaded.blocks.size() == 3);
    SG_CHECK(loaded.edges.size() == 5);
    SG_CHECK(loaded.characters.size() == 2);
    SG_CHECK(loaded.locations.size() == 2);

    GitManager git(tmp_dir);
    std::string git_out;
    SG_CHECK(git.init_repo(&git_out));
    SG_CHECK(git.is_repo());
    SG_CHECK(git.snapshot("V1 初始大纲快照（中文提交测试）", &git_out));
    SG_CHECK(git.create_and_switch_branch("ending-betrayal", &git_out));
    SG_CHECK(git.current_branch() == "ending-betrayal");
    auto branches = git.list_branches();
    SG_CHECK(branches.size() >= 2);
    auto commits = git.recent_commits(5);
    SG_CHECK(!commits.empty());
    SG_CHECK(commits[0].message.find("中文提交测试") != std::string::npos);

    // 测试 4：层级 Markdown 与 TXT 文件导出（含中文文件名）
    std::string md = Exporter::to_markdown(loaded, true);
    SG_CHECK(md.find("# 雾港编年史") != std::string::npos);
    SG_CHECK(md.find("## 第一章：雾夜来信") != std::string::npos);
    SG_CHECK(md.find("### 1.1 码头暗号") != std::string::npos);
    auto txt_path = tmp_dir / path_from_utf8("导出测试_纯文本.txt");
    SG_CHECK(Exporter::export_plain_text_file(loaded, txt_path, &err));
    SG_CHECK(std::filesystem::exists(txt_path));

    // 测试 5：JsonValue 代理对 (Emoji) 解析与序列化往返
    JsonValue j_emoji = JsonValue::parse(R"({"text":"起航\uD83D\uDE80测试"})");
    SG_CHECK(j_emoji.at_or_null("text").as_string() == "起航\xF0\x9F\x9A\x80测试");

    // 测试 6：AI + 人工双轨混用（正文/总结双轨解析、衔接续写、摘要提取、持久化向后兼容与导出）
    {
        StoryBlock hb;
        hb.id = "blk_h1";
        hb.title = "人工与AI混写幕";
        hb.human_content = "人工开篇第一段：林砚推开沉重的铁门，铜表停在三点一刻。";
        hb.content = "AI草稿段：门缝里漏出一缕冰冷海风。";
        hb.human_summary = "人工定调：林砚推门入密室，发现铜表停摆。";
        hb.summary = "AI摘要：主角进入房间。";
        SG_CHECK(hb.authoring_badge() == "hybrid");
        SG_CHECK(hb.effective_content() == hb.human_content);
        SG_CHECK(hb.effective_summary() == hb.human_summary);

        hb.content_mode = "ai_first";
        hb.summary_mode = "ai_first";
        SG_CHECK(hb.effective_content() == hb.content);
        SG_CHECK(hb.effective_summary() == hb.summary);

        hb.content_mode = "merge";
        hb.summary_mode = "merge";
        std::string merged_con = hb.effective_content();
        std::string merged_sum = hb.effective_summary();
        SG_CHECK(merged_con.find("人工开篇第一段") != std::string::npos &&
                 merged_con.find("AI草稿段") != std::string::npos);
        SG_CHECK(merged_sum.find("【人工总结】") != std::string::npos &&
                 merged_sum.find("【AI 简述】") != std::string::npos);

        // Build summary prompt falls back to human_content when AI content is blank
        StoryBlock h_only;
        h_only.id = "blk_h_only";
        h_only.title = "纯手写章";
        h_only.human_content = "纯粹手写的一整段剧情，没有经过 AI 生成。";
        SG_CHECK(h_only.authoring_badge() == "human");
        SG_CHECK(ContextCompiler::build_summary_prompt(h_only).find("纯粹手写的一整段剧情") != std::string::npos);

        // Compile context with upstream human block + continue_from_human=true
        NovelProject hp;
        hp.project_id = "hybrid_proj";
        hp.title = "混写测试工程";
        h_only.human_summary = "纯手写总结锚点。";
        h_only.timeline_order = 1;
        hp.blocks[h_only.id] = h_only;

        StoryBlock h_next;
        h_next.id = "blk_h_next";
        h_next.title = "承接手写续写章";
        h_next.prompt = "承接上文继续揭示黑影身份。";
        h_next.human_content = "灯芯噼啪一声爆开，阴影里缓缓走出一道熟悉的轮廓。";
        h_next.timeline_order = 2;
        hp.blocks[h_next.id] = h_next;
        hp.edges["he1"] = {"he1", EdgeDomain::StoryLine, h_only.id, h_next.id, "手写主线", "#10B981", true, {60, 0}, {-60, 0}};

        CompileOptions hopts;
        hopts.continue_from_human = true;
        hopts.upstream_tail_chars = 80;
        auto hctx = ContextCompiler::compile_for_block(hp, h_next.id, hopts);
        SG_CHECK(hctx.tail_excerpt_block_id == h_only.id);
        SG_CHECK(hctx.cacheable_context.find("纯手写总结锚点") != std::string::npos);
        SG_CHECK(hctx.dynamic_user_prompt.find("纯粹手写的一整段剧情") != std::string::npos);
        SG_CHECK(hctx.dynamic_user_prompt.find("人工撰写区写好的本块既有正文") != std::string::npos);
        SG_CHECK(hctx.dynamic_user_prompt.find("灯芯噼啪一声爆开") != std::string::npos);

        // Save/Load roundtrip + legacy JSON compatibility + Exporter
        auto hdir = std::filesystem::temp_directory_path() / path_from_utf8("storygraph_混写单测");
        std::filesystem::remove_all(hdir);
        std::string herr;
        hp.blocks[hb.id] = hb;
        SG_CHECK(ProjectStore::save(hp, hdir, &herr));
        NovelProject hloaded;
        SG_CHECK(ProjectStore::load(hdir, hloaded, &herr));
        SG_CHECK(hloaded.blocks.at(hb.id).human_content == hb.human_content);
        SG_CHECK(hloaded.blocks.at(hb.id).human_summary == hb.human_summary);
        SG_CHECK(hloaded.blocks.at(hb.id).content_mode == "merge");
        SG_CHECK(hloaded.blocks.at(hb.id).summary_mode == "merge");

        // Legacy block JSON without human_* keys defaults cleanly to human_first
        {
            std::ofstream lfs(hdir / "blocks" / "blk_legacy.json", std::ios::binary);
            SG_CHECK(lfs.good());
            lfs << R"({"id":"blk_legacy","title":"旧版块","content":"旧版AI正文","summary":"旧版简述"})";
            lfs.close();
            NovelProject leg_loaded;
            SG_CHECK(ProjectStore::load(hdir, leg_loaded, &herr));
            const auto& lg = leg_loaded.blocks.at("blk_legacy");
            SG_CHECK(lg.content_mode == "human_first" && lg.summary_mode == "human_first");
            SG_CHECK(lg.effective_content() == "旧版AI正文" && lg.effective_summary() == "旧版简述");
            SG_CHECK(lg.authoring_badge() == "ai");
        }

        std::string hmd = Exporter::to_markdown(hloaded, true);
        std::string htxt = Exporter::to_plain_text(hloaded);
        SG_CHECK(hmd.find("纯粹手写的一整段剧情") != std::string::npos);
        SG_CHECK(hmd.find("【人工总结】") != std::string::npos);
        SG_CHECK(htxt.find("人工开篇第一段") != std::string::npos);
        std::filesystem::remove_all(hdir);
    }

    // 测试 7：物件设定及其他设定（持久化、陈旧清理、自动随持有者注入上下文、Chat 上下文、Trace 与 Markdown 附录）
    {
        NovelProject sp = proj;
        LoreSetting compass;
        compass.id = "set_compass";
        compass.kind = "item";
        compass.name = "裂纹黄铜罗盘";
        compass.category = "关键道具";
        compass.function_summary = "靠近深海磁矿或沉船残骸时会发热蜂鸣，指针直指异常源。";
        compass.holder_ids = {"char_lin"};
        compass.holder_notes = "林砚随身贴身保管";
        compass.location_id = "loc_dock";
        compass.description = "十年前沉船案遗留物，表盘玻璃有斜裂纹。";
        compass.accent_color = "#14B8A6";
        compass.order_index = 1;

        LoreSetting rule;
        rule.id = "set_curfew";
        rule.kind = "other";
        rule.name = "海雾宵禁条例";
        rule.category = "世界规则";
        rule.function_summary = "浓雾可见度低于二十步即启动港务宵禁。";
        rule.description = "私自调阅十年前沉船档案视同叛港重罪。";
        rule.accent_color = "#A78BFA";
        rule.order_index = 2;

        sp.settings[compass.id] = compass;
        sp.settings[rule.id] = rule;
        sp.blocks["blk_s2"].setting_ids = {"set_curfew"};

        // blk_s2 显式关联了 set_curfew，且参与人物包含 char_lin，应同时自动注入持有物件 set_compass
        auto sctx = ContextCompiler::compile_for_block(sp, "blk_s2");
        SG_CHECK(sctx.cacheable_context.find("裂纹黄铜罗盘") != std::string::npos);
        SG_CHECK(sctx.cacheable_context.find("发热蜂鸣") != std::string::npos);
        SG_CHECK(sctx.cacheable_context.find("海雾宵禁条例") != std::string::npos);

        std::string schat = ContextCompiler::build_chat_context(sp, "blk_s2");
        SG_CHECK(schat.find("物件与其他设定") != std::string::npos);
        SG_CHECK(schat.find("裂纹黄铜罗盘") != std::string::npos);

        auto strace = ContextCompiler::trace_by_setting(sp, "set_curfew");
        SG_CHECK(strace.size() == 1 && strace[0].block_id == "blk_s2");

        auto sdir = std::filesystem::temp_directory_path() / path_from_utf8("storygraph_物件设定单测");
        std::filesystem::remove_all(sdir);
        std::string serr;
        SG_CHECK(ProjectStore::save(sp, sdir, &serr));
        SG_CHECK(std::filesystem::exists(sdir / "settings" / "set_compass.json"));
        SG_CHECK(std::filesystem::exists(sdir / "settings" / "set_curfew.json"));

        NovelProject sloaded;
        SG_CHECK(ProjectStore::load(sdir, sloaded, &serr));
        SG_CHECK(sloaded.settings.size() == 2);
        SG_CHECK(sloaded.settings.at("set_compass").holder_ids.size() == 1 &&
                 sloaded.settings.at("set_compass").holder_ids[0] == "char_lin");
        SG_CHECK(sloaded.blocks.at("blk_s2").setting_ids.size() == 1 &&
                 sloaded.blocks.at("blk_s2").setting_ids[0] == "set_curfew");

        // 删除后保存应自动清理陈旧 JSON
        sloaded.settings.erase("set_curfew");
        SG_CHECK(ProjectStore::save(sloaded, sdir, &serr));
        SG_CHECK(!std::filesystem::exists(sdir / "settings" / "set_curfew.json"));

        std::string smd = Exporter::to_markdown(sp, true);
        SG_CHECK(smd.find("附录：物件与其他设定") != std::string::npos);
        SG_CHECK(smd.find("裂纹黄铜罗盘") != std::string::npos);
        std::filesystem::remove_all(sdir);
    }

    std::filesystem::remove_all(tmp_dir);
    // 7. v0.2.2 校验：子块防跨场景抢戏边界 & 物件按需出场约束 & 默认模型 deepseek-flash
    {
        NovelProject p2;
        assert(p2.ai_config.model == "deepseek-flash");
        p2.title = "边界测试";
        p2.global_style_prompt = "单女主锁死，严禁抢戏。";

        StoryBlock ch;
        ch.id = "ch1";
        ch.title = "第1章";
        ch.children_ids = {"s1", "s2"};
        p2.blocks[ch.id] = ch;

        StoryBlock s1;
        s1.id = "s1";
        s1.parent_id = "ch1";
        s1.title = "1-1 铺垫";
        s1.prompt = "只写开场对峙";
        s1.order_index = 0;
        p2.blocks[s1.id] = s1;

        StoryBlock s2;
        s2.id = "s2";
        s2.parent_id = "ch1";
        s2.title = "1-2 终局高潮";
        s2.human_summary = "主角召唤终极魔剑反杀全场。";
        s2.order_index = 1;
        p2.blocks[s2.id] = s2;

        auto c2 = ContextCompiler::compile_for_block(p2, "s1");
        assert(c2.system_prompt.find("全局写作要求与铁律") != std::string::npos);
        assert(c2.system_prompt.find("单女主锁死") != std::string::npos);
        assert(c2.dynamic_user_prompt.find("剧情边界红线") != std::string::npos);
        assert(c2.dynamic_user_prompt.find("1-2 终局高潮") != std::string::npos);
    }

    // Verify StoryBlock::last_reasoning persists in project.json while excluded from export & context
    {
        auto tmp = std::filesystem::temp_directory_path() / "sg_test_last_reasoning";
        std::filesystem::remove_all(tmp);
        std::filesystem::create_directories(tmp);
        NovelProject rp;
        rp.title = "ReasoningTest";
        StoryBlock b;
        b.id = "blk_r1";
        b.title = "第一章";
        b.content = "月光洒在甲板上。";
        b.last_reasoning = "内部推演：先铺垫海雾氛围再引出线索。";
        rp.blocks[b.id] = b;
        std::string err;
        assert(ProjectStore::save(rp, tmp, &err));
        NovelProject loaded;
        assert(ProjectStore::load(tmp, loaded, &err));
        assert(loaded.blocks.at("blk_r1").last_reasoning == b.last_reasoning);
        std::string md = Exporter::to_markdown(loaded, true);
        assert(md.find("内部推演") == std::string::npos);
        auto ctx = ContextCompiler::compile_for_block(loaded, "blk_r1");
        assert(ctx.system_prompt.find("内部推演") == std::string::npos);
        assert(ctx.user_prompt.find("内部推演") == std::string::npos);
        std::filesystem::remove_all(tmp);
    }

    // v0.2.4: Atomic write + rolling backup + 100-chapter / ~500k-char stress test
    {
        auto tmp = std::filesystem::temp_directory_path() / "sg_test_atomic_and_stress";
        std::filesystem::remove_all(tmp);
        std::filesystem::create_directories(tmp);

        NovelProject big;
        big.title = "五十万字长篇压测";
        std::string para;
        for (int k = 0; k < 50; ++k) para += "海雾漫过古老的灯塔，潮声在礁石间回荡，林砚握紧了手中的黄铜罗盘。";
        for (int ch = 1; ch <= 100; ++ch) {
            StoryBlock b;
            b.id = "blk_ch_" + std::to_string(ch);
            b.title = "第" + std::to_string(ch) + "章";
            b.content = para + para + para;
            b.order_index = ch;
            big.blocks[b.id] = std::move(b);
        }
        std::string err;
        auto t0 = std::chrono::steady_clock::now();
        assert(ProjectStore::save(big, tmp, &err));
        auto t1 = std::chrono::steady_clock::now();

        big.blocks["blk_ch_1"].content += "新增结尾。";
        assert(ProjectStore::save(big, tmp, &err));
        assert(std::filesystem::exists(tmp / ".storygraph_backups"));
        int tmp_leftovers = 0;
        for (const auto& entry : std::filesystem::recursive_directory_iterator(tmp)) {
            if (entry.path().filename().string().find(".tmp.") != std::string::npos) ++tmp_leftovers;
        }
        assert(tmp_leftovers == 0);

        NovelProject reloaded;
        auto t2 = std::chrono::steady_clock::now();
        assert(ProjectStore::load(tmp, reloaded, &err));
        auto t3 = std::chrono::steady_clock::now();
        assert(reloaded.blocks.size() == 100);
        assert(reloaded.blocks.at("blk_ch_1").content == big.blocks.at("blk_ch_1").content);

        auto save_ms = std::chrono::duration_cast<std::chrono::milliseconds>(t1 - t0).count();
        auto load_ms = std::chrono::duration_cast<std::chrono::milliseconds>(t3 - t2).count();
        std::cout << "[BENCH] 100-chapter (~500k chars) atomic save=" << save_ms << "ms, load=" << load_ms << "ms\n";
        std::filesystem::remove_all(tmp);
    }

    // v0.2.4 hotfix: verify GitManager ignores .storygraph_backups/ and *.tmp.*
    {
        auto gtmp = std::filesystem::temp_directory_path() / "sg_test_gitignore_backups";
        std::filesystem::remove_all(gtmp);
        std::filesystem::create_directories(gtmp);
        GitManager gm(gtmp);
        std::string gout;
        if (gm.init_repo(&gout)) {
            std::ifstream ifs(gtmp / ".gitignore", std::ios::binary);
            std::ostringstream oss;
            oss << ifs.rdbuf();
            std::string gi = oss.str();
            assert(gi.find(".storygraph_backups/") != std::string::npos);
            assert(gi.find("*.tmp.*") != std::string::npos);
        }
        std::filesystem::remove_all(gtmp);
    }

    // v0.2.5: Codex 自动提及识别 + 轻量伏笔账本 + 独立只读审稿编译器
    {
        NovelProject p5 = proj;
        // 新增未显式关联到 blk_s2 的人物、地点与物件，在 blk_s2 正文/prompt 中提及
        Character unlinked_char;
        unlinked_char.id = "char_captain";
        unlinked_char.name = "老船长陈伯";
        unlinked_char.role = "知情人";
        unlinked_char.profile = "守口如瓶，左手缺无名指";
        p5.characters[unlinked_char.id] = unlinked_char;

        Location unlinked_loc;
        unlinked_loc.id = "loc_lighthouse";
        unlinked_loc.name = "废弃灯塔";
                unlinked_loc.description = "十年前沉船夜曾熄灯十分钟";
        p5.locations[unlinked_loc.id] = unlinked_loc;

        LoreSetting unlinked_item;
        unlinked_item.id = "set_key";
        unlinked_item.kind = "item";
        unlinked_item.name = "黄铜密匙";
        unlinked_item.function_summary = "开启灯塔底舱铁箱的唯一钥匙";
        p5.settings[unlinked_item.id] = unlinked_item;

        LoreSetting fs_open;
        fs_open.id = "set_fs_open";
        fs_open.kind = "foreshadow";
        fs_open.status = "open";
        fs_open.name = "灯塔熄灯十分钟之谜";
        fs_open.category = "核心悬念";
        fs_open.function_summary = "沉船当晚灯塔为何突然熄灯";
        p5.settings[fs_open.id] = fs_open;

        LoreSetting fs_resolved;
        fs_resolved.id = "set_fs_done";
        fs_resolved.kind = "foreshadow";
        fs_resolved.status = "resolved";
        fs_resolved.name = "已回收的旧船票伏笔";
        fs_resolved.function_summary = "已在第一章揭晓";
        p5.settings[fs_resolved.id] = fs_resolved;

        Character single_cjk;
        single_cjk.id = "char_single_cjk";
        single_cjk.name = "雾";
        single_cjk.role = "单字名防误匹配测试";
        p5.characters[single_cjk.id] = single_cjk;

        p5.blocks["blk_s2"].prompt += " 浓雾中提到老船长陈伯曾把黄铜密匙藏在废弃灯塔。";

        // 1) 持久化往返验证 kind="foreshadow" 与 status="open"/"resolved"
        auto fdir = std::filesystem::temp_directory_path() / "sg_test_v025_features";
        std::filesystem::remove_all(fdir);
        std::string ferr;
        SG_CHECK(ProjectStore::save(p5, fdir, &ferr));
        NovelProject p5_loaded;
        SG_CHECK(ProjectStore::load(fdir, p5_loaded, &ferr));
        SG_CHECK(p5_loaded.settings.at("set_fs_open").kind == "foreshadow");
        SG_CHECK(p5_loaded.settings.at("set_fs_open").status == "open");
        SG_CHECK(p5_loaded.settings.at("set_fs_done").status == "resolved");
        std::filesystem::remove_all(fdir);

        // 2) 自动提及识别 + 未回收伏笔自动注入稳定前缀
        auto c5 = ContextCompiler::compile_for_block(p5_loaded, "blk_s2");
        SG_CHECK(c5.cacheable_context.find("老船长陈伯") != std::string::npos);
        SG_CHECK(c5.cacheable_context.find("[自动提及]") != std::string::npos);
        SG_CHECK(c5.cacheable_context.find("废弃灯塔") != std::string::npos);
        SG_CHECK(c5.cacheable_context.find("黄铜密匙 [自动提及]") != std::string::npos);
        SG_CHECK(c5.cacheable_context.find("单字名防误匹配测试") == std::string::npos);
        SG_CHECK(c5.cacheable_context.find("灯塔熄灯十分钟之谜") != std::string::npos);
        SG_CHECK(c5.cacheable_context.find("已回收的旧船票伏笔") == std::string::npos);

        // 3) Chat 上下文也应包含未回收伏笔账本
        std::string chat5 = ContextCompiler::build_chat_context(p5_loaded, "blk_s2");
        SG_CHECK(chat5.find("灯塔熄灯十分钟之谜") != std::string::npos);

        // 4) 独立只读审稿编译器不修改原块，输出含审稿准则与未回收伏笔
        std::string before_content = p5_loaded.blocks["blk_s2"].content;
        auto rev = ContextCompiler::compile_for_review(p5_loaded, "blk_s2");
        SG_CHECK(rev.system_prompt.find("只读") != std::string::npos || rev.system_prompt.find("审稿") != std::string::npos);
        SG_CHECK(rev.cacheable_context.find("灯塔熄灯十分钟之谜") != std::string::npos);
        SG_CHECK(rev.dynamic_user_prompt.find("待审稿") != std::string::npos);
        SG_CHECK(rev.dynamic_user_prompt.find("全书未回收伏笔账本") == std::string::npos);
        SG_CHECK(p5_loaded.blocks["blk_s2"].content == before_content);
    }

    std::cout << "[PASS] All StoryGraph C++20 core unit tests passed! (estimated_tokens="
              << ctx.estimated_tokens << ")\n";
    return 0;
}
