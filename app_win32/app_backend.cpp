#include "app_backend.hpp"
#include "secret_store.hpp"

#include "storygraph/context_compiler.hpp"
#include "storygraph/exporter.hpp"
#include "storygraph/git_manager.hpp"
#include "storygraph/project_store.hpp"
#include "storygraph/utf8_path.hpp"

#include <shellapi.h>
#include <shlobj.h>
#include <shobjidl.h>

#include <algorithm>
#include <filesystem>
#include <iostream>

namespace storygraph::win32 {

std::string AppBackend::trim_str(const std::string& s) {
    size_t b = s.find_first_not_of(" \t\r\n");
    if (b == std::string::npos) return "";
    size_t e = s.find_last_not_of(" \t\r\n");
    return s.substr(b, e - b + 1);
}

std::string AppBackend::strip_markdown_fence(const std::string& raw) {
    std::string t = trim_str(raw);
    if (t.rfind("```", 0) == 0) {
        size_t nl = t.find('\n');
        if (nl != std::string::npos) t = t.substr(nl + 1);
        size_t end_fence = t.rfind("```");
        if (end_fence != std::string::npos) t = t.substr(0, end_fence);
    }
    return trim_str(t);
}

const std::vector<std::string>& AppBackend::all_provider_ids() {
    static const std::vector<std::string> ids = {
        "deepseek", "doubao_web", "gemini", "claude", "qwen", "openai", "ollama", "custom"
    };
    return ids;
}

JsonValue AppBackend::cap_to_json(const ModelCapabilityInfo& c) {
    JsonValue item = JsonValue::object();
    item["id"] = c.id;
    item["displayName"] = c.display_name;
    item["provider"] = c.provider;
    item["supportsThinking"] = c.supports_thinking;
    item["thinkingProtocol"] = c.thinking_protocol;
    item["supportsCache"] = c.supports_cache;
    item["contextWindow"] = c.context_window;
    item["liveDetected"] = c.live_detected;
    JsonValue lvls = JsonValue::array();
    for (const auto& l : c.thinking_levels) {
        JsonValue opt = JsonValue::object();
        opt["id"] = l.id;
        opt["label"] = l.label;
        lvls.push_back(std::move(opt));
    }
    item["thinkingLevels"] = std::move(lvls);
    return item;
}

void AppBackend::reap_finished_workers() {
    std::vector<std::thread> to_join;
    {
        std::lock_guard<std::mutex> lk(workers_mu_);
        for (auto it = workers_.begin(); it != workers_.end();) {
            if (it->done && it->done->load()) {
                if (it->thread.joinable()) to_join.push_back(std::move(it->thread));
                it = workers_.erase(it);
            } else {
                ++it;
            }
        }
    }
    for (auto& t : to_join) {
        if (t.joinable()) t.join();
    }
}

void AppBackend::spawn_worker(std::function<void()> fn) {
    reap_finished_workers();
    auto done = std::make_shared<std::atomic<bool>>(false);
    std::thread th([fn = std::move(fn), done]() mutable {
        struct DoneGuard {
            std::shared_ptr<std::atomic<bool>> flag;
            ~DoneGuard() {
                if (flag) flag->store(true);
            }
        } guard{done};
        try {
            if (fn) fn();
        } catch (...) {
        }
    });
    std::lock_guard<std::mutex> lk(workers_mu_);
    workers_.push_back(ManagedWorker{std::move(th), std::move(done)});
}

void AppBackend::cancel_and_join_workers() {
    std::vector<ManagedWorker> pending;
    {
        std::lock_guard<std::mutex> lk(workers_mu_);
        pending.swap(workers_);
    }
    for (auto& w : pending) {
        if (w.thread.joinable()) w.thread.join();
    }
}

void AppBackend::register_bg_cancel(const std::shared_ptr<CancelToken>& tok) {
    if (!tok) return;
    std::lock_guard<std::mutex> lk(bg_cancels_mu_);
    bg_cancels_.push_back(tok);
}

void AppBackend::unregister_bg_cancel(const std::shared_ptr<CancelToken>& tok) {
    if (!tok) return;
    std::lock_guard<std::mutex> lk(bg_cancels_mu_);
    bg_cancels_.erase(
        std::remove(bg_cancels_.begin(), bg_cancels_.end(), tok),
        bg_cancels_.end());
}

AppBackend::AppBackend() {
    init_default_profiles();
    usage_tracker_.set_storage_path(app_config_dir() / "usage_stats.json");
    usage_tracker_.load();

    load_demo_project_internal();
    load_app_config();
    sync_project_ai_config();

    if (!workspace_dir_.empty()) {
        std::filesystem::path p = path_from_utf8(workspace_dir_);
        std::error_code ec;
        if (std::filesystem::exists(p / "project.json", ec)) {
            if (!open_workspace_dir(workspace_dir_, false)) {
                workspace_dir_.clear();
                load_demo_project_internal();
            }
        } else {
            workspace_dir_.clear();
        }
    }
}

AppBackend::~AppBackend() {
    detach_ui();
    if (oauth_cancel_flag_) oauth_cancel_flag_->store(true);
    if (active_ai_cancel_) active_ai_cancel_->cancel();
    {
        std::lock_guard<std::mutex> lk(bg_cancels_mu_);
        for (const auto& tok : bg_cancels_) {
            if (tok) tok->cancel();
        }
        bg_cancels_.clear();
    }
    cancel_and_join_workers();
}

void AppBackend::attach_ui(
    HWND owner_hwnd,
    std::function<void(const std::string&)> post_json_cb,
    std::function<void(std::function<void()>)> dispatch_ui_cb,
    DoubaoHostActions doubao_actions) {
    owner_hwnd_ = owner_hwnd;
    post_json_ = std::move(post_json_cb);
    dispatch_ui_ = std::move(dispatch_ui_cb);
    doubao_actions_ = std::move(doubao_actions);
    alive_->store(true);
    update_host_window_title();
    if (active_provider_ == "doubao_web" && doubao_actions_.set_visible) {
        doubao_visible_ = true;
        doubao_actions_.set_visible(true);
    }
}

void AppBackend::detach_ui() {
    alive_->store(false);
    owner_hwnd_ = nullptr;
    post_json_ = nullptr;
    dispatch_ui_ = nullptr;
    doubao_actions_ = {};
    active_doubao_on_done_ = nullptr;
    active_doubao_req_id_.clear();
}

void AppBackend::load_demo_project_internal() {
    ++project_epoch_;
    int saved_tail = project_.ai_config.upstream_tail_chars;
    int saved_chat_lim = project_.ai_config.max_chat_context_tokens;

    project_ = NovelProject{};
    project_.project_id = "storygraph_demo";
    project_.title = "雾港编年史（示例工程）";
    project_.author = "独立作者";
    project_.global_style_prompt = "冷峻克制的奇幻悬疑风格，第三人称限知视角，注重环境氛围与人物微动作。";
    project_.ai_config.upstream_tail_chars = saved_tail;
    project_.ai_config.max_chat_context_tokens = saved_chat_lim;

    project_.characters["char_lin"] = {"char_lin", "林砚", "主角 / 前制图师", "随身携带裂纹黄铜罗盘，擅长从旧海图与潮汐推算暗流。", "#10B981", {120, 140}};
    project_.characters["char_su"] = {"char_su", "苏衡", "钟表匠 / 线人", "十年前沉船案唯一幸存知情人，习惯敲击铜表盖打暗号。", "#38BDF8", {470, 130}};
    project_.characters["char_shen"] = {"char_shen", "沈铎", "港务稽查长", "表面维持雾港宵禁秩序，暗中封锁白岩灯塔档案。", "#F43F5E", {295, 340}};

    project_.edges["rel_1"] = {"rel_1", EdgeDomain::CharacterRel, "char_lin", "char_su", "十年旧友 / 暗中接头", "#38BDF8", false, {80, -35}, {-80, 35}};
    project_.edges["rel_2"] = {"rel_2", EdgeDomain::CharacterRel, "char_shen", "char_lin", "高压监视与试探", "#F43F5E", true, {-50, -45}, {50, 45}};
    project_.edges["rel_3"] = {"rel_3", EdgeDomain::CharacterRel, "char_shen", "char_su", "追查失踪证人", "#F59E0B", true, {55, -35}, {-55, 35}};

    project_.locations["loc_dock"] = {"loc_dock", "旧雾港三号码头", "", "终年被灰白海雾笼罩的废弃货运泊位，涨潮时铁链作响。", {170, 250}, 78, "#F59E0B"};
    project_.locations["loc_tower"] = {"loc_tower", "白岩灯塔", "", "海岬尽头的古老灯塔，地下暗室藏着十年前的航海日志。", {540, 145}, 72, "#60A5FA"};
    project_.locations["loc_guild"] = {"loc_guild", "海图公会旧馆", "", "收藏旧纪元航海图卷的石砌档案楼，夜间由自动铜锁把守。", {330, 410}, 66, "#A78BFA"};

    project_.edges["route_1"] = {"route_1", EdgeDomain::LocationRoute, "loc_dock", "loc_tower", "退潮礁石小道（步行40分钟）", "#F59E0B", false, {60, -45}, {-60, 45}};
    project_.edges["route_2"] = {"route_2", EdgeDomain::LocationRoute, "loc_dock", "loc_guild", "雾港石阶路（15分钟）", "#A78BFA", false, {35, 50}, {-35, -50}};

    LoreSetting set_compass;
    set_compass.id = "set_compass";
    set_compass.kind = "item";
    set_compass.name = "裂纹黄铜罗盘";
    set_compass.category = "关键道具";
    set_compass.function_summary = "靠近深海磁矿或旧纪元沉船残骸时会发热蜂鸣，指针越过正北直指异常源。";
    set_compass.holder_ids = {"char_lin"};
    set_compass.holder_notes = "林砚随身贴身保管，平时看似失灵";
    set_compass.location_id = "loc_dock";
    set_compass.description = "十年前沉船案后流传下来的黄铜导航仪，表盘玻璃有一道斜裂纹，仅在接触公会火漆或强磁源时激活。";
    set_compass.accent_color = "#14B8A6";
    set_compass.order_index = 1;
    project_.settings[set_compass.id] = set_compass;

    LoreSetting set_ticket;
    set_ticket.id = "set_ticket";
    set_ticket.kind = "item";
    set_ticket.name = "半张焦黑船票";
    set_ticket.category = "特殊文献 / 证物";
    set_ticket.function_summary = "保留十年前失踪船只编号与海图公会火漆残痕，是核对白岩灯塔封存档案的关键凭证。";
    set_ticket.holder_ids = {"char_lin", "char_su"};
    set_ticket.holder_notes = "原由苏衡暗中保存，霜降夜在三号码头移交给林砚";
    set_ticket.location_id = "loc_tower";
    set_ticket.description = "半截被海水与烟火灼焦的旧船票，背面印着公会内部才懂的暗码编号。";
    set_ticket.accent_color = "#F59E0B";
    set_ticket.order_index = 2;
    project_.settings[set_ticket.id] = set_ticket;

    LoreSetting set_curfew;
    set_curfew.id = "set_curfew";
    set_curfew.kind = "other";
    set_curfew.name = "雾港宵禁条例与公会档案制度";
    set_curfew.category = "世界规则 / 势力制度";
    set_curfew.function_summary = "浓雾可见度低于二十步即启动全港宵禁；旧纪元海图与沉船卷宗由双铜锁密室封存。";
    set_curfew.holder_ids = {"char_shen"};
    set_curfew.holder_notes = "由港务稽查署与海图公会联合执行";
    set_curfew.location_id = "loc_guild";
    set_curfew.description = "任何未经稽查长与公会执事双重签印私自调阅十年前沉船档案者，一律以叛港重罪论处。";
    set_curfew.accent_color = "#A78BFA";
    set_curfew.order_index = 3;
    project_.settings[set_curfew.id] = set_curfew;

    StoryBlock ch1;
    ch1.id = "blk_ch1";
    ch1.title = "第一章：雾夜来信";
    ch1.prompt = "开篇建立旧雾港的压抑氛围，引出十年前沉船案的线索与主角林砚的调查动机。";
    ch1.summary = "林砚收到无名来信后夜赴旧雾港三号码头接头，拿到半张焦黑船票并启程前往白岩灯塔。";
    ch1.children_ids = {"blk_s1", "blk_s2"};
    ch1.character_ids = {"char_lin", "char_su"};
    ch1.location_id = "loc_dock";
    ch1.timeline_label = "新历302年·霜降夜";
    ch1.timeline_order = 10;
    ch1.pos = {110, 150};
    ch1.accent_color = "#6366F1";
    ch1.order_index = 1;

    StoryBlock ch2;
    ch2.id = "blk_ch2";
    ch2.title = "第二章：灯塔暗室";
    ch2.prompt = "承接第一章结尾，林砚潜入白岩灯塔地下暗室寻找第二艘船的航海日志，与沈铎正面交锋。请引用 @blk_s1:full 的焦黑船票细节。";
    ch2.summary = "林砚在灯塔暗室核对焦黑船票编号时被沈铎堵截，双方就十年前的封存档案展开暗中试探。";
    ch2.character_ids = {"char_lin", "char_shen"};
    ch2.setting_ids = {"set_ticket", "set_curfew"};
    ch2.location_id = "loc_tower";
    ch2.timeline_label = "新历302年·霜降次日凌晨";
    ch2.timeline_order = 20;
    ch2.pos = {500, 150};
    ch2.accent_color = "#10B981";
    ch2.order_index = 2;

    StoryBlock ch3;
    ch3.id = "blk_ch3";
    ch3.title = "支线：海图公会密档";
    ch3.prompt = "支线伏笔：解释苏衡为何只敢在雾夜现身，埋下公会底层密室的坐标线索。";
    ch3.summary = "苏衡在海图公会旧馆留下铜表齿轮印记，暗示真正篡改航线的人来自公会内部。";
    ch3.character_ids = {"char_su", "char_shen"};
    ch3.location_id = "loc_guild";
    ch3.timeline_label = "新历302年·霜降夜 21:00";
    ch3.timeline_order = 9;
    ch3.pos = {310, 390};
    ch3.accent_color = "#EC4899";
    ch3.order_index = 3;

    StoryBlock s1;
    s1.id = "blk_s1";
    s1.parent_id = "blk_ch1";
    s1.title = "1.1 码头暗号";
    s1.prompt = "写苏衡在雾中现身，敲三下铜表盖，悄悄塞给林砚半张焦黑船票。";
    s1.content = "海雾湿冷得像浸透了盐水的旧布。苏衡没有回头，只用指节轻敲了三下铜表盖，低声道：『白岩底下有第二艘船。』擦肩而过时，半张焦黑的船票滑进了林砚的袖口，边缘还留着公会火漆的残痕。";
    s1.summary = "苏衡在三号码头用铜表暗号与林砚接头，交出半张带公会火漆残痕的焦黑船票，指出白岩底下有第二艘船。";
    s1.children_ids = {"blk_s1_b1"};
    s1.character_ids = {"char_lin", "char_su"};
    s1.setting_ids = {"set_ticket"};
    s1.location_id = "loc_dock";
    s1.timeline_label = "霜降夜 22:00";
    s1.timeline_order = 11;
    s1.pos = {130, 160};
    s1.accent_color = "#38BDF8";
    s1.order_index = 1;

    StoryBlock s1_b1;
    s1_b1.id = "blk_s1_b1";
    s1_b1.parent_id = "blk_s1";
    s1_b1.title = "1.1.1 铜表暗语细节（孙块）";
    s1_b1.prompt = "特写描写裂纹黄铜罗盘与苏衡铜表的共鸣，展现三级嵌套子块拆解能力。";
    s1_b1.content = "怀里的裂纹黄铜罗盘忽然轻震了一下，指针越过正北，固执地偏往白岩海岬的方向。";
    s1_b1.human_content = "指腹触到焦黑船票火漆的瞬间，贴身藏着的裂纹黄铜罗盘猛地发烫，黄铜表盘发出一声几不可闻的蜂鸣——失灵三年的指针越过正北，死死钉在白岩海岬方向。";
    s1_b1.summary = "林砚的裂纹黄铜罗盘在接触船票瞬间发生异常偏转，指向白岩海岬。";
    s1_b1.human_summary = "【人工定调】罗盘异常偏转是白岩灯塔地下藏有磁矿与第二艘沉船的关键伏笔。";
    s1_b1.content_mode = "human_first";
    s1_b1.summary_mode = "merge";
    s1_b1.character_ids = {"char_lin"};
    s1_b1.setting_ids = {"set_compass", "set_ticket"};
    s1_b1.location_id = "loc_dock";
    s1_b1.timeline_label = "霜降夜 22:05";
    s1_b1.timeline_order = 11;
    s1_b1.pos = {180, 160};
    s1_b1.accent_color = "#A78BFA";
    s1_b1.order_index = 1;

    StoryBlock s2;
    s2.id = "blk_s2";
    s2.parent_id = "blk_ch1";
    s2.title = "1.2 礁石潜行";
    s2.prompt = "林砚趁退潮沿礁石小道赶往白岩灯塔，察觉身后有巡逻灯影跟踪。请参考 @blk_s1:full 中的火漆与暗号细节。";
    s2.summary = "林砚沿退潮礁石道潜行前往白岩灯塔，发现港务稽查长沈铎的人已在暗处尾随。";
    s2.character_ids = {"char_lin", "char_shen"};
    s2.location_id = "loc_tower";
    s2.timeline_label = "霜降夜 23:10";
    s2.timeline_order = 12;
    s2.pos = {520, 160};
    s2.accent_color = "#F59E0B";
    s2.order_index = 2;

    project_.blocks[ch1.id] = ch1;
    project_.blocks[ch2.id] = ch2;
    project_.blocks[ch3.id] = ch3;
    project_.blocks[s1.id] = s1;
    project_.blocks[s1_b1.id] = s1_b1;
    project_.blocks[s2.id] = s2;

    project_.edges["edge_ch1_ch2"] = {"edge_ch1_ch2", EdgeDomain::StoryLine, "blk_ch1", "blk_ch2", "主线·沉船追查", "#38BDF8", true, {95, -25}, {-95, 25}};
    project_.edges["edge_ch3_ch2"] = {"edge_ch3_ch2", EdgeDomain::StoryLine, "blk_ch3", "blk_ch2", "暗线·公会火漆伏笔", "#EC4899", true, {80, -40}, {-80, 40}};
    project_.edges["edge_s1_s2"] = {"edge_s1_s2", EdgeDomain::StoryLine, "blk_s1", "blk_s2", "线索·焦黑船票", "#F59E0B", true, {85, 0}, {-85, 0}};

    current_parent_id_.clear();
    selected_block_id_ = "blk_ch1";
    chat_history_.clear();
    pending_candidates_.clear();
    clear_undo_history();
    dirty_ = false;
    advance_id_counter_from_project();
    sync_project_ai_config();
}

void AppBackend::advance_id_counter_from_project() {
    auto scan = [&](const std::string& id) {
        size_t pos = id.rfind('_');
        if (pos == std::string::npos) return;
        try {
            int val = std::stoi(id.substr(pos + 1));
            if (val >= id_counter_) id_counter_ = val + 1;
        } catch (...) {
        }
    };
    for (const auto& [id, _] : project_.blocks) scan(id);
    for (const auto& [id, _] : project_.edges) scan(id);
    for (const auto& [id, _] : project_.characters) scan(id);
    for (const auto& [id, _] : project_.locations) scan(id);
    for (const auto& [id, _] : project_.settings) scan(id);
}

std::string AppBackend::next_id(const std::string& prefix) {
    while (true) {
        std::string cand = prefix + "_" + std::to_string(++id_counter_);
        if (!project_.blocks.count(cand) &&
            !project_.edges.count(cand) &&
            !project_.characters.count(cand) &&
            !project_.locations.count(cand) &&
            !project_.settings.count(cand)) {
            return cand;
        }
    }
}

void AppBackend::set_dirty(bool dirty) {
    if (dirty_ != dirty) {
        dirty_ = dirty;
        update_host_window_title();
    }
}

std::string AppBackend::window_title_utf8() const {
    std::string title = "StoryGraph Studio — " + (project_.title.empty() ? "未命名小说" : project_.title);
    if (dirty_) title += " *";
    if (!workspace_dir_.empty()) {
        title += " [" + workspace_dir_ + "]";
    }
    return title;
}

void AppBackend::update_host_window_title() const {
    if (owner_hwnd_) {
        std::wstring wt = utf8_to_wide(window_title_utf8());
        SetWindowTextW(owner_hwnd_, wt.c_str());
    }
}

void AppBackend::post_json_obj(const JsonValue& val) const {
    if (post_json_) {
        post_json_(val.dump(0));
    }
}

void AppBackend::push_full_state() const {
    JsonValue msg = JsonValue::object();
    msg["type"] = "state";
    msg["payload"] = build_full_state_json();
    post_json_obj(msg);
}

void AppBackend::push_selection_changed() {
    JsonValue env = JsonValue::object();
    env["type"] = "selection_changed";
    env["selectedBlockId"] = selected_block_id_;
    env["currentParentId"] = current_parent_id_;
    post_json_obj(env);
}

void AppBackend::push_block_patch(const std::string& block_id) {
    auto it = project_.blocks.find(block_id);
    if (it == project_.blocks.end()) {
        push_full_state();
        return;
    }
    const auto& b = it->second;
    JsonValue item = JsonValue::object();
    item["id"] = b.id;
    item["parentId"] = b.parent_id;
    JsonValue kids = JsonValue::array();
    for (const auto& k : b.children_ids) kids.push_back(k);
    item["childrenIds"] = std::move(kids);
    item["title"] = b.title;
    item["prompt"] = b.prompt;
    item["content"] = b.content;
    item["summary"] = b.summary;
    item["humanContent"] = b.human_content;
    item["humanSummary"] = b.human_summary;
    item["contentMode"] = StoryBlock::normalize_hybrid_mode(b.content_mode);
    item["summaryMode"] = StoryBlock::normalize_hybrid_mode(b.summary_mode);
    item["effectiveContent"] = b.effective_content();
    item["effectiveSummary"] = b.effective_summary();
    item["authoringBadge"] = b.authoring_badge();
    JsonValue cids = JsonValue::array();
    for (const auto& c : b.character_ids) cids.push_back(c);
    item["characterIds"] = std::move(cids);
    JsonValue sids = JsonValue::array();
    for (const auto& s : b.setting_ids) sids.push_back(s);
    item["settingIds"] = std::move(sids);
    item["locationId"] = b.location_id;
    item["timelineLabel"] = b.timeline_label;
    item["timelineOrder"] = b.timeline_order;
    item["x"] = b.pos.x;
    item["y"] = b.pos.y;
    item["width"] = b.size.x;
    item["height"] = b.size.y;
    item["accentColor"] = b.accent_color;
    item["orderIndex"] = b.order_index;

    JsonValue env = JsonValue::object();
    env["type"] = "block_patched";
    env["block"] = std::move(item);
    env["lastReasoning"] = b.last_reasoning;
    env["selectedBlockId"] = selected_block_id_;
    env["currentParentId"] = current_parent_id_;
    env["dirty"] = dirty_;
    env["canUndo"] = !undo_stack_.empty();
    env["canRedo"] = !redo_stack_.empty();
    env["undoLabel"] = undo_stack_.empty() ? "" : undo_stack_.back().label;
    env["redoLabel"] = redo_stack_.empty() ? "" : redo_stack_.back().label;
    post_json_obj(env);
}

void AppBackend::push_dirty_flag() const {
    JsonValue msg = JsonValue::object();
    msg["type"] = "dirty_changed";
    msg["dirty"] = dirty_;
    msg["canUndo"] = !undo_stack_.empty();
    msg["canRedo"] = !redo_stack_.empty();
    msg["undoLabel"] = undo_stack_.empty() ? "" : undo_stack_.back().label;
    msg["redoLabel"] = redo_stack_.empty() ? "" : redo_stack_.back().label;
    post_json_obj(msg);
}

void AppBackend::push_toast(const std::string& msg, bool is_error) const {
    JsonValue j = JsonValue::object();
    j["type"] = "toast";
    j["message"] = msg;
    j["isError"] = is_error;
    post_json_obj(j);
}

std::string AppBackend::pick_folder_dialog(HWND owner, const std::wstring& title) {
    IFileOpenDialog* dlg = nullptr;
    HRESULT hr = CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&dlg));
    if (FAILED(hr) || !dlg) return "";

    DWORD options = 0;
    if (SUCCEEDED(dlg->GetOptions(&options))) {
        dlg->SetOptions(options | FOS_PICKFOLDERS | FOS_PATHMUSTEXIST | FOS_FORCEFILESYSTEM);
    }
    dlg->SetTitle(title.c_str());

    std::string result;
    if (SUCCEEDED(dlg->Show(owner))) {
        IShellItem* item = nullptr;
        if (SUCCEEDED(dlg->GetResult(&item)) && item) {
            PWSTR pszPath = nullptr;
            if (SUCCEEDED(item->GetDisplayName(SIGDN_FILESYSPATH, &pszPath)) && pszPath) {
                result = wide_to_utf8(pszPath);
                CoTaskMemFree(pszPath);
            }
            item->Release();
        }
    }
    dlg->Release();
    return result;
}

std::string AppBackend::pick_save_file_dialog(
    HWND owner,
    const std::wstring& title,
    const std::wstring& default_filename,
    const std::wstring& filter_label,
    const std::wstring& filter_pattern,
    const std::wstring& default_ext) {
    IFileSaveDialog* dlg = nullptr;
    HRESULT hr = CoCreateInstance(CLSID_FileSaveDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&dlg));
    if (FAILED(hr) || !dlg) return "";

    COMDLG_FILTERSPEC spec[] = {
        {filter_label.c_str(), filter_pattern.c_str()},
        {L"所有文件 (*.*)", L"*.*"},
    };
    dlg->SetFileTypes(2, spec);
    dlg->SetTitle(title.c_str());
    dlg->SetFileName(default_filename.c_str());
    dlg->SetDefaultExtension(default_ext.c_str());

    std::string result;
    if (SUCCEEDED(dlg->Show(owner))) {
        IShellItem* item = nullptr;
        if (SUCCEEDED(dlg->GetResult(&item)) && item) {
            PWSTR pszPath = nullptr;
            if (SUCCEEDED(item->GetDisplayName(SIGDN_FILESYSPATH, &pszPath)) && pszPath) {
                result = wide_to_utf8(pszPath);
                CoTaskMemFree(pszPath);
            }
            item->Release();
        }
    }
    dlg->Release();
    return result;
}

bool AppBackend::open_workspace_dir(const std::string& dir_utf8, bool save_to_config) {
    if (dir_utf8.empty()) return false;
    std::filesystem::path dir = path_from_utf8(dir_utf8);
    NovelProject loaded;
    std::string err;
    if (!ProjectStore::load(dir, loaded, &err)) {
        return false;
    }

    ++project_epoch_;
    if (active_ai_cancel_) active_ai_cancel_->cancel();
    ai_busy_ = false;
    ai_task_kind_.clear();
    ai_target_block_id_.clear();

    project_ = std::move(loaded);
    if (!project_.ai_config.provider.empty() && provider_profiles_.count(project_.ai_config.provider)) {
        active_provider_ = project_.ai_config.provider;
        if (!project_.ai_config.model.empty()) {
            provider_profiles_[active_provider_].model = project_.ai_config.model;
        }
        if (!project_.ai_config.thinking_level.empty()) {
            provider_profiles_[active_provider_].thinking_level = project_.ai_config.thinking_level;
        }
    }
    sync_project_ai_config();

    workspace_dir_ = dir_utf8;
    current_parent_id_.clear();
    selected_block_id_.clear();
    auto roots = project_.root_block_ids();
    if (!roots.empty()) selected_block_id_ = roots.front();
    chat_history_.clear();
    pending_candidates_.clear();
    clear_undo_history();
    advance_id_counter_from_project();
    set_dirty(false);
    update_host_window_title();

    if (save_to_config) save_app_config();
    return true;
}

bool AppBackend::save_workspace_dir(const std::string& dir_utf8, bool save_to_config) {
    if (dir_utf8.empty()) return false;
    sync_project_ai_config();
    std::string err;
    if (!ProjectStore::save(project_, path_from_utf8(dir_utf8), &err)) {
        push_toast("保存工作区失败：" + err, true);
        return false;
    }
    workspace_dir_ = dir_utf8;
    set_dirty(false);
    update_host_window_title();
    if (save_to_config) save_app_config();
    return true;
}

bool AppBackend::save_workspace_interactive(HWND hwnd) {
    std::string target = workspace_dir_;
    if (target.empty()) {
        target = pick_folder_dialog(hwnd, L"选择小说工作区保存文件夹");
        if (target.empty()) return false;
    }
    if (!save_workspace_dir(target, true)) {
        return false;
    }
    push_full_state();
    push_toast("工作区已保存至：" + workspace_dir_, false);
    return true;
}

bool AppBackend::confirm_discard_or_save_if_dirty(HWND hwnd, const wchar_t* prompt_text) {
    if (!dirty_) return true;
    int choice = MessageBoxW(
        hwnd,
        prompt_text,
        L"StoryGraph Studio — 保存确认",
        MB_YESNOCANCEL | MB_ICONQUESTION | MB_DEFBUTTON1);
    if (choice == IDYES) {
        return save_workspace_interactive(hwnd);
    }
    if (choice == IDNO) {
        return true;
    }
    return false;
}

bool AppBackend::handle_close_request(HWND hwnd) {
    return confirm_discard_or_save_if_dirty(
        hwnd,
        L"当前小说工程有尚未保存的修改。\n是否在退出软件前保存至本地工作区文件夹？");
}

ModelCapabilityInfo AppBackend::resolve_active_capability() const {
    const auto& ap = active_profile();
    auto dit = detected_models_.find(active_provider_);
    if (dit != detected_models_.end()) {
        for (const auto& m : dit->second) {
            if (m.id == ap.model) return m;
        }
    }
    return AiClient::infer_model_capability(active_provider_, ap.model);
}

void AppBackend::handle_web_message(const std::string& raw_json) {
    try {
        JsonValue msg = JsonValue::parse(raw_json);
        std::string type = msg.at_or_null("type").as_string();
        if (type == "init") {
            push_full_state();
            if (has_usable_credential(active_profile()) && !detected_models_.count(active_provider_)) {
                start_detect_models(true);
            }
            return;
        }
        if (type == "select_block") {
            selected_block_id_ = msg.at_or_null("blockId").as_string();
            push_selection_changed();
            return;
        }
        if (type == "navigate_parent") {
            current_parent_id_ = msg.at_or_null("parentId").as_string();
            push_selection_changed();
            return;
        }
        if (type == "open_workspace") {
            if (!confirm_discard_or_save_if_dirty(
                    owner_hwnd_,
                    L"当前小说工程有未保存的修改。\n打开新工作区前是否先保存？")) {
                return;
            }
            std::string dir = msg.at_or_null("dir").as_string();
            if (dir.empty()) {
                dir = pick_folder_dialog(owner_hwnd_, L"选择已有小说工作区文件夹（包含 project.json）");
                if (dir.empty()) return;
            }
            if (!open_workspace_dir(dir, true)) {
                push_toast("所选文件夹不是有效工程（未找到 project.json），请先新建或保存工程到该目录", true);
                return;
            }
            push_full_state();
            push_toast("已打开工作区：" + workspace_dir_, false);
            return;
        }
        if (type == "save_workspace") {
            save_workspace_interactive(owner_hwnd_);
            return;
        }
        if (type == "save_workspace_as") {
            std::string dir = pick_folder_dialog(owner_hwnd_, L"选择要保存的小说工作区文件夹");
            if (dir.empty()) return;
            if (save_workspace_dir(dir, true)) {
                push_full_state();
                push_toast("已另存至工作区：" + workspace_dir_, false);
            }
            return;
        }
        if (type == "new_project") {
            if (!confirm_discard_or_save_if_dirty(
                    owner_hwnd_,
                    L"当前小说工程有未保存的修改。\n新建空白工程前是否先保存？")) {
                return;
            }
            ++project_epoch_;
            if (active_ai_cancel_) active_ai_cancel_->cancel();
            ai_busy_ = false;
            ai_task_kind_.clear();
            ai_target_block_id_.clear();
            int saved_tail = project_.ai_config.upstream_tail_chars;
            int saved_chat_lim = project_.ai_config.max_chat_context_tokens;

            project_ = NovelProject{};
            project_.project_id = "proj_" + std::to_string(++id_counter_);
            std::string title = msg.at_or_null("title").as_string("未命名长篇小说");
            project_.title = title.empty() ? "未命名长篇小说" : title;
            project_.author = msg.at_or_null("author").as_string("作者");
            project_.ai_config.upstream_tail_chars = saved_tail;
            project_.ai_config.max_chat_context_tokens = saved_chat_lim;
            sync_project_ai_config();

            StoryBlock ch1;
            ch1.id = "blk_1";
            ch1.title = "第一章：序幕";
            ch1.prompt = "在这里写下第一章的写作要求，然后点击右侧「AI 沿故事线续写」。";
            ch1.timeline_label = "第一天";
            ch1.timeline_order = 10;
            ch1.pos = {160, 160};
            ch1.accent_color = "#6366F1";
            ch1.order_index = 1;
            project_.blocks[ch1.id] = ch1;

            workspace_dir_.clear();
            current_parent_id_.clear();
            selected_block_id_ = "blk_1";
            chat_history_.clear();
            pending_candidates_.clear();
            clear_undo_history();
            set_dirty(false);
            update_host_window_title();
            push_full_state();
            push_toast("已新建空白小说工程，记得选择工作区文件夹保存", false);
            return;
        }
        if (type == "load_demo") {
            if (!confirm_discard_or_save_if_dirty(
                    owner_hwnd_,
                    L"当前小说工程有未保存的修改。\n加载示例工程前是否先保存？")) {
                return;
            }
            load_demo_project_internal();
            workspace_dir_.clear();
            update_host_window_title();
            push_full_state();
            push_toast("已恢复《雾港编年史》示例工程", false);
            return;
        }
        if (type == "preview_context") {
            std::string bid = msg.at_or_null("blockId").as_string();
            CompileOptions opts;
            opts.max_upstream_depth = 12;
            opts.max_context_tokens = active_profile().max_context_tokens;
            opts.upstream_tail_chars = project_.ai_config.upstream_tail_chars;
            opts.continue_from_human = msg.at_or_null("continueFromHuman").as_bool(false);
            auto ctx = ContextCompiler::compile_for_block(project_, bid, opts);
            JsonValue resp = JsonValue::object();
            resp["type"] = "context_preview";
            resp["blockId"] = bid;
            resp["systemPrompt"] = ctx.system_prompt;
            resp["cacheableContext"] = ctx.cacheable_context;
            resp["dynamicUserPrompt"] = ctx.dynamic_user_prompt;
            resp["userPrompt"] = ctx.user_prompt;
            resp["estimatedTokens"] = ctx.estimated_tokens;
            resp["tokenBudget"] = ctx.token_budget;
            resp["truncated"] = ctx.truncated;
            resp["droppedUpstreamCount"] = static_cast<int>(ctx.dropped_upstream_ids.size());
            resp["tailExcerptBlockId"] = ctx.tail_excerpt_block_id;
            resp["tailExcerptChars"] = ctx.tail_excerpt_chars;
            resp["upstreamCount"] = static_cast<int>(ctx.upstream_summary_ids.size());
            resp["fullDetailCount"] = static_cast<int>(ctx.full_detail_ids.size());
            resp["cycleDetected"] = ctx.cycle_detected;
            post_json_obj(resp);
            return;
        }
        if (type == "open_external_url") {
            std::string url = trim_str(msg.at_or_null("url").as_string());
            if (url.rfind("https://", 0) == 0 || url.rfind("http://", 0) == 0) {
                ShellExecuteW(nullptr, L"open", utf8_to_wide(url).c_str(), nullptr, nullptr, SW_SHOWNORMAL);
            }
            return;
        }

        if (handle_graph_or_tool_message(type, msg)) return;

        // 配置与账号认证消息
        if (type == "switch_provider" || type == "select_model" || type == "select_thinking_level" ||
            type == "save_summary_config" || type == "save_provider_config" || type == "save_ai_config" ||
            type == "detect_models" || type == "probe_model" || type == "oauth_login" ||
            type == "oauth_cancel" || type == "account_login" || type == "logout_provider" ||
            type == "usage_clear_model" || type == "usage_clear_all" || type == "usage_export_csv") {
            handle_config_message(type, msg);
            return;
        }

        // 流式 AI 生成、划词局部改写、候选稿审阅、停止与讨论
        if (type == "ai_generate_block") {
            start_generate_block(
                msg.at_or_null("blockId").as_string(),
                msg.at_or_null("continueFromHuman").as_bool(false));
            return;
        }
        if (type == "ai_rewrite_selection") {
            start_rewrite_selection(
                msg.at_or_null("blockId").as_string(),
                msg.at_or_null("beforeText").as_string(),
                msg.at_or_null("selectedText").as_string(),
                msg.at_or_null("afterText").as_string(),
                msg.at_or_null("mode").as_string("rewrite"),
                msg.at_or_null("instruction").as_string(),
                msg.at_or_null("targetField").as_string("content"));
            return;
        }
        if (type == "ai_accept_candidate") {
            accept_candidate(
                msg.at_or_null("blockId").as_string(),
                msg.at_or_null("applyMode").as_string("replace"),
                msg.at_or_null("autoSummary").as_bool(true),
                msg.at_or_null("targetField").as_string(""));
            return;
        }
        if (type == "clear_block_reasoning") {
            std::string bid = msg.at_or_null("blockId").as_string();
            auto bit = project_.blocks.find(bid);
            if (bit != project_.blocks.end() && !bit->second.last_reasoning.empty()) {
                bit->second.last_reasoning.clear();
                set_dirty(true);
                push_full_state();
            }
            return;
        }
        if (type == "ai_discard_candidate") {
            discard_candidate(msg.at_or_null("blockId").as_string());
            return;
        }
        if (type == "ai_cancel") {
            cancel_ai_task();
            return;
        }
        if (type == "ai_generate_summary") {
            start_generate_summary(msg.at_or_null("blockId").as_string(), false);
            return;
        }
        if (type == "ai_review_block") {
            start_review_block(msg.at_or_null("blockId").as_string());
            return;
        }
        if (type == "ai_chat") {
            start_chat(
                msg.at_or_null("message").as_string(),
                msg.at_or_null("autoApply").as_bool(false));
            return;
        }
        if (type == "apply_ai_actions") {
            int chat_idx = msg.at_or_null("chatIndex").as_int(-1);
            std::string actions_json = msg.at_or_null("actionsJson").as_string();
            if (chat_idx >= 0 && static_cast<size_t>(chat_idx) < chat_history_.size() && actions_json.empty()) {
                actions_json = chat_history_[static_cast<size_t>(chat_idx)].actions_json;
            }
            std::string report;
            if (apply_actions_json(actions_json, &report)) {
                if (chat_idx >= 0 && static_cast<size_t>(chat_idx) < chat_history_.size()) {
                    chat_history_[static_cast<size_t>(chat_idx)].applied = true;
                }
                push_full_state();
                push_toast(report, false);
            } else {
                push_toast(report, true);
            }
            return;
        }
        if (type == "clear_chat") {
            chat_history_.clear();
            push_full_state();
            return;
        }
        if (type == "doubao_toggle_panel") {
            doubao_visible_ = !doubao_visible_;
            if (doubao_actions_.set_visible) doubao_actions_.set_visible(doubao_visible_);
            push_doubao_status();
            return;
        }
        if (type == "doubao_set_visible") {
            doubao_visible_ = msg.at_or_null("visible").as_bool(true);
            if (doubao_actions_.set_visible) doubao_actions_.set_visible(doubao_visible_);
            push_doubao_status();
            return;
        }
        if (type == "doubao_set_width") {
            doubao_width_ = std::clamp(msg.at_or_null("width").as_int(460), 340, 760);
            if (doubao_actions_.set_width) doubao_actions_.set_width(doubao_width_);
            push_doubao_status();
            return;
        }
        if (type == "doubao_reload") {
            doubao_visible_ = true;
            if (doubao_actions_.set_visible) doubao_actions_.set_visible(true);
            if (doubao_actions_.reload) doubao_actions_.reload();
            push_doubao_status();
            return;
        }
        if (type == "doubao_new_chat") {
            doubao_visible_ = true;
            if (doubao_actions_.set_visible) doubao_actions_.set_visible(true);
            if (doubao_actions_.navigate) doubao_actions_.navigate("https://www.doubao.com/chat/");
            push_doubao_status();
            push_toast("已在右侧豆包内置浏览器打开新对话页", false);
            return;
        }
        if (type == "doubao_capture_latest") {
            if (!doubao_visible_) {
                doubao_visible_ = true;
                if (doubao_actions_.set_visible) doubao_actions_.set_visible(true);
                push_doubao_status();
            }
            if (doubao_actions_.capture_latest) doubao_actions_.capture_latest();
            return;
        }
    } catch (const std::exception& ex) {
        push_toast(std::string("指令处理异常：") + ex.what(), true);
    }
}

JsonValue AppBackend::build_doubao_state_json() const {
    JsonValue d = JsonValue::object();
    d["visible"] = doubao_visible_;
    d["width"] = doubao_width_;
    d["ready"] = doubao_ready_;
    d["generating"] = doubao_generating_;
    d["url"] = doubao_url_;
    d["title"] = doubao_title_;
    d["messageCount"] = doubao_msg_count_;
    d["activeReqId"] = active_doubao_req_id_;
    return d;
}

void AppBackend::push_doubao_status() const {
    JsonValue ev = JsonValue::object();
    ev["type"] = "doubao_status";
    ev["payload"] = build_doubao_state_json();
    post_json_obj(ev);
}

void AppBackend::handle_doubao_web_message(const std::string& raw_json) {
    try {
        JsonValue msg = JsonValue::parse(raw_json);
        std::string type = msg.at_or_null("type").as_string();

        if (type == "doubao_status") {
            doubao_ready_ = msg.at_or_null("ready").as_bool(false);
            doubao_generating_ = msg.at_or_null("generating").as_bool(false);
            doubao_url_ = msg.at_or_null("url").as_string();
            doubao_title_ = msg.at_or_null("title").as_string();
            doubao_msg_count_ = msg.at_or_null("messageCount").as_int(0);
            push_doubao_status();
            return;
        }

        if (type == "doubao_host_error") {
            std::string err = msg.at_or_null("error").as_string("内置豆包浏览器初始化失败");
            push_toast(err, true);
            if (!active_doubao_req_id_.empty()) {
                auto cb = std::move(active_doubao_on_done_);
                active_doubao_on_done_ = nullptr;
                active_doubao_req_id_.clear();
                ChatCompletionResult res;
                res.ok = false;
                res.error_message = err;
                if (cb) cb(std::move(res));
            }
            return;
        }

        if (type == "doubao_progress") {
            std::string req_id = msg.at_or_null("reqId").as_string();
            if (active_doubao_req_id_.empty() || req_id != active_doubao_req_id_) return;
            std::string full_text = msg.at_or_null("text").as_string();
            std::string full_reason = msg.at_or_null("reasoning").as_string();

            std::string text_delta;
            bool need_reset = false;
            if (full_text.size() >= active_doubao_last_text_.size() &&
                full_text.compare(0, active_doubao_last_text_.size(), active_doubao_last_text_) == 0) {
                text_delta = full_text.substr(active_doubao_last_text_.size());
            } else {
                need_reset = true;
                text_delta = full_text;
            }

            std::string reason_delta;
            if (!need_reset &&
                full_reason.size() >= active_doubao_last_reasoning_.size() &&
                full_reason.compare(0, active_doubao_last_reasoning_.size(), active_doubao_last_reasoning_) == 0) {
                reason_delta = full_reason.substr(active_doubao_last_reasoning_.size());
            } else {
                need_reset = true;
                reason_delta = full_reason;
            }

            active_doubao_last_text_ = full_text;
            active_doubao_last_reasoning_ = full_reason;

            if (need_reset) {
                JsonValue reset_ev = JsonValue::object();
                reset_ev["type"] = "ai_stream_delta";
                reset_ev["taskKind"] = active_doubao_stream_kind_;
                reset_ev["blockId"] = active_doubao_target_block_id_;
                reset_ev["model"] = "doubao-web";
                reset_ev["textDelta"] = "";
                reset_ev["reasoningDelta"] = "";
                reset_ev["reset"] = true;
                post_json_obj(reset_ev);
                text_delta = full_text;
                reason_delta = full_reason;
            }

            if (!text_delta.empty() || !reason_delta.empty()) {
                JsonValue ev = JsonValue::object();
                ev["type"] = "ai_stream_delta";
                ev["taskKind"] = active_doubao_stream_kind_;
                ev["blockId"] = active_doubao_target_block_id_;
                ev["model"] = "doubao-web";
                ev["textDelta"] = text_delta;
                ev["reasoningDelta"] = reason_delta;
                ev["reset"] = false;
                post_json_obj(ev);
            }
            return;
        }

        if (type == "doubao_done" || type == "doubao_cancelled" || type == "doubao_error") {
            std::string req_id = msg.at_or_null("reqId").as_string();
            if (active_doubao_req_id_.empty() || (!req_id.empty() && req_id != active_doubao_req_id_)) return;
            auto cb = std::move(active_doubao_on_done_);
            active_doubao_on_done_ = nullptr;
            active_doubao_req_id_.clear();
            active_doubao_last_text_.clear();
            active_doubao_last_reasoning_.clear();
            push_doubao_status();

            ChatCompletionResult res;
            if (type == "doubao_done") {
                res.ok = true;
                res.content = msg.at_or_null("text").as_string();
                res.reasoning_content = msg.at_or_null("reasoning").as_string();
            } else if (type == "doubao_cancelled") {
                res.ok = false;
                res.cancelled = true;
                res.content = msg.at_or_null("text").as_string();
                res.reasoning_content = msg.at_or_null("reasoning").as_string();
                res.error_message = "已手动停止豆包网页生成";
            } else {
                res.ok = false;
                res.error_message = msg.at_or_null("error").as_string("豆包网页版调用失败");
            }
            if (cb) cb(std::move(res));
            return;
        }

        if (type == "doubao_manual_capture") {
            bool ok = msg.at_or_null("ok").as_bool(false);
            if (!ok) {
                push_toast(msg.at_or_null("error").as_string("未能抓取到豆包最新回复"), true);
                return;
            }
            std::string text = trim_str(msg.at_or_null("text").as_string());
            std::string reason = trim_str(msg.at_or_null("reasoning").as_string());
            if (text.empty()) {
                push_toast("豆包最新回复为空", true);
                return;
            }
            UiChatEntry entry;
            entry.role = "assistant";
            entry.text = text;
            entry.reasoning = reason;
            entry.actions_json = extract_actions_json_from_reply(text);
            chat_history_.push_back(std::move(entry));
            push_full_state();
            push_toast("已抓取右侧豆包最新回复并同步至「AI 互动」面板", false);
            return;
        }
    } catch (...) {
    }
}

JsonValue AppBackend::build_git_info_json() const {
    JsonValue g = JsonValue::object();
    g["bound"] = !workspace_dir_.empty();
    if (workspace_dir_.empty()) {
        g["isRepo"] = false;
        g["currentBranch"] = "未绑定工作区";
        g["branches"] = JsonValue::array();
        g["commits"] = JsonValue::array();
        return g;
    }
    GitManager gm(path_from_utf8(workspace_dir_));
    bool is_repo = gm.is_repo();
    g["isRepo"] = is_repo;
    if (!is_repo) {
        g["currentBranch"] = "未初始化 Git";
        g["branches"] = JsonValue::array();
        g["commits"] = JsonValue::array();
        return g;
    }
    std::string cur = gm.current_branch();
    g["currentBranch"] = cur.empty() ? "HEAD" : cur;
    JsonValue branches = JsonValue::array();
    for (const auto& b : gm.list_branches()) branches.push_back(b);
    g["branches"] = std::move(branches);

    JsonValue commits = JsonValue::array();
    for (const auto& c : gm.recent_commits(20)) {
        JsonValue item = JsonValue::object();
        item["hash"] = c.hash;
        item["date"] = c.date;
        item["message"] = c.message;
        commits.push_back(std::move(item));
    }
    g["commits"] = std::move(commits);
    return g;
}

JsonValue AppBackend::build_full_state_json() const {
    JsonValue root = JsonValue::object();

    JsonValue proj = JsonValue::object();
    proj["projectId"] = project_.project_id;
    proj["title"] = project_.title;
    proj["author"] = project_.author;
    proj["globalStylePrompt"] = project_.global_style_prompt;
    proj["workspaceDir"] = workspace_dir_;
    proj["dirty"] = dirty_;
    proj["selectedBlockId"] = selected_block_id_;
    proj["currentParentId"] = current_parent_id_;
    root["project"] = std::move(proj);

    JsonValue blocks = JsonValue::array();
    for (const auto& [id, b] : project_.blocks) {
        JsonValue item = JsonValue::object();
        item["id"] = b.id;
        item["parentId"] = b.parent_id;
        JsonValue kids = JsonValue::array();
        for (const auto& k : b.children_ids) kids.push_back(k);
        item["childrenIds"] = std::move(kids);
        item["title"] = b.title;
        item["prompt"] = b.prompt;
        item["content"] = b.content;
        item["summary"] = b.summary;
        item["humanContent"] = b.human_content;
        item["humanSummary"] = b.human_summary;
        item["contentMode"] = StoryBlock::normalize_hybrid_mode(b.content_mode);
        item["summaryMode"] = StoryBlock::normalize_hybrid_mode(b.summary_mode);
        item["effectiveContent"] = b.effective_content();
        item["effectiveSummary"] = b.effective_summary();
        item["authoringBadge"] = b.authoring_badge();
        JsonValue cids = JsonValue::array();
        for (const auto& c : b.character_ids) cids.push_back(c);
        item["characterIds"] = std::move(cids);
        JsonValue sids = JsonValue::array();
        for (const auto& s : b.setting_ids) sids.push_back(s);
        item["settingIds"] = std::move(sids);
        item["locationId"] = b.location_id;
        item["timelineLabel"] = b.timeline_label;
        item["timelineOrder"] = b.timeline_order;
        item["x"] = b.pos.x;
        item["y"] = b.pos.y;
        item["width"] = b.size.x;
        item["height"] = b.size.y;
        item["accentColor"] = b.accent_color;
        item["orderIndex"] = b.order_index;
        blocks.push_back(std::move(item));
    }
    root["blocks"] = std::move(blocks);

    JsonValue edges = JsonValue::array();
    for (const auto& [id, e] : project_.edges) {
        JsonValue item = JsonValue::object();
        item["id"] = e.id;
        item["domain"] = to_string(e.domain);
        item["sourceId"] = e.source_id;
        item["targetId"] = e.target_id;
        item["label"] = e.label;
        item["color"] = e.color;
        item["directed"] = e.directed;
        item["c1x"] = e.ctrl1_offset.x;
        item["c1y"] = e.ctrl1_offset.y;
        item["c2x"] = e.ctrl2_offset.x;
        item["c2y"] = e.ctrl2_offset.y;
        edges.push_back(std::move(item));
    }
    root["edges"] = std::move(edges);

    JsonValue chars = JsonValue::array();
    for (const auto& [id, c] : project_.characters) {
        JsonValue item = JsonValue::object();
        item["id"] = c.id;
        item["name"] = c.name;
        item["role"] = c.role;
        item["profile"] = c.profile;
        item["accentColor"] = c.accent_color;
        item["x"] = c.pos.x;
        item["y"] = c.pos.y;
        chars.push_back(std::move(item));
    }
    root["characters"] = std::move(chars);

    JsonValue locs = JsonValue::array();
    for (const auto& [id, l] : project_.locations) {
        JsonValue item = JsonValue::object();
        item["id"] = l.id;
        item["name"] = l.name;
        item["parentRegionId"] = l.parent_region_id;
        item["description"] = l.description;
        item["mapX"] = l.map_coord.x;
        item["mapY"] = l.map_coord.y;
        item["radius"] = l.map_radius;
        item["regionColor"] = l.region_color;
        locs.push_back(std::move(item));
    }
    root["locations"] = std::move(locs);

    JsonValue sets = JsonValue::array();
    for (const auto& [id, st] : project_.settings) {
        JsonValue item = JsonValue::object();
        item["id"] = st.id;
        item["kind"] = LoreSetting::normalize_kind(st.kind);
        item["status"] = LoreSetting::normalize_status(st.status);
        item["name"] = st.name;
        item["category"] = st.category;
        item["functionSummary"] = st.function_summary;
        JsonValue hids = JsonValue::array();
        for (const auto& h : st.holder_ids) hids.push_back(h);
        item["holderIds"] = std::move(hids);
        item["holderNotes"] = st.holder_notes;
        item["locationId"] = st.location_id;
        item["description"] = st.description;
        item["accentColor"] = st.accent_color;
        item["orderIndex"] = st.order_index;
        sets.push_back(std::move(item));
    }
    root["settings"] = std::move(sets);

    const auto& ap = active_profile();
    JsonValue ai = JsonValue::object();
    ai["provider"] = ap.provider;
    ai["authMode"] = ap.auth_mode;
    ai["baseUrl"] = ap.base_url;
    ai["apiKey"] = ap.api_key;
    ai["model"] = ap.model;
    ai["thinkingLevel"] = ap.thinking_level;
    ai["temperature"] = ap.temperature;
    ai["maxContextTokens"] = ap.max_context_tokens;
    ai["upstreamTailChars"] = project_.ai_config.upstream_tail_chars;
    ai["maxChatContextTokens"] = project_.ai_config.max_chat_context_tokens;
    root["aiConfig"] = std::move(ai);

    JsonValue sc = JsonValue::object();
    sc["enabled"] = summary_config_.enabled;
    sc["provider"] = summary_config_.provider;
    sc["model"] = summary_config_.model;
    root["summaryConfig"] = std::move(sc);

    root["activeProvider"] = active_provider_;
    JsonValue profs = JsonValue::object();
    for (const auto& [pid, p] : provider_profiles_) {
        JsonValue pj = JsonValue::object();
        pj["provider"] = p.provider;
        pj["baseUrl"] = p.base_url;
        pj["authMode"] = p.auth_mode;
        pj["apiKey"] = p.api_key;
        pj["oauthClientId"] = p.oauth_client_id;
        pj["oauthClientSecret"] = p.oauth_client_secret;
        pj["oauthAuthUrl"] = p.oauth_auth_url;
        pj["oauthTokenUrl"] = p.oauth_token_url;
        pj["oauthScope"] = p.oauth_scope;
        pj["hasOauthToken"] = !p.oauth_access_token.empty();
        pj["oauthExpiresAt"] = p.oauth_expires_at;
        pj["loginUrl"] = p.login_url;
        pj["loginUsername"] = p.login_username;
        pj["accountLabel"] = p.account_label;
        pj["model"] = p.model;
        pj["thinkingLevel"] = p.thinking_level;
        pj["temperature"] = p.temperature;
        pj["maxContextTokens"] = p.max_context_tokens;
        profs[pid] = std::move(pj);
    }
    root["providerProfiles"] = std::move(profs);

    JsonValue det_arr = JsonValue::array();
    auto dit = detected_models_.find(active_provider_);
    if (dit != detected_models_.end()) {
        for (const auto& m : dit->second) det_arr.push_back(cap_to_json(m));
    }
    root["detectedModels"] = std::move(det_arr);
    root["activeModelCapability"] = cap_to_json(resolve_active_capability());
    root["modelsDetecting"] = models_detecting_;
    root["modelDetectError"] = model_detect_error_;
    root["authBusy"] = auth_busy_;
    root["probeBusy"] = probe_busy_;

    JsonValue pr = JsonValue::object();
    pr["ok"] = last_probe_.ok;
    pr["latencyMs"] = last_probe_.latency_ms;
    pr["thinkingAccepted"] = last_probe_.thinking_accepted;
    pr["usageReturned"] = last_probe_.usage_returned;
    pr["cacheReturned"] = last_probe_.cache_returned;
    pr["summary"] = last_probe_.summary;
    pr["errorMessage"] = last_probe_.error_message;
    root["lastProbe"] = std::move(pr);

    root["usage"] = usage_tracker_.to_json(active_provider_, ap.model);
    root["aiBusy"] = ai_busy_;
    root["aiTaskKind"] = ai_task_kind_;
    root["aiTargetBlockId"] = ai_target_block_id_;

    JsonValue cands = JsonValue::object();
    for (const auto& [bid, c] : pending_candidates_) {
        JsonValue cj = JsonValue::object();
        cj["blockId"] = c.block_id;
        cj["mode"] = c.mode;
        cj["targetField"] = c.target_field;
        cj["oldContent"] = c.old_content;
        cj["candidateContent"] = c.candidate_content;
        cj["oldSelection"] = c.old_selection;
        cj["newSelection"] = c.new_selection;
        cj["reasoning"] = c.reasoning;
        cj["instruction"] = c.instruction;
        cj["partialCancelled"] = c.partial_cancelled;
        cands[bid] = std::move(cj);
    }
    root["pendingCandidates"] = std::move(cands);

    JsonValue lrs = JsonValue::object();
    for (const auto& [bid, blk] : project_.blocks) {
        if (!blk.last_reasoning.empty()) lrs[bid] = blk.last_reasoning;
    }
    root["lastBlockReasonings"] = std::move(lrs);

    JsonValue undo = JsonValue::object();
    undo["canUndo"] = !undo_stack_.empty();
    undo["canRedo"] = !redo_stack_.empty();
    undo["undoLabel"] = undo_stack_.empty() ? "" : undo_stack_.back().label;
    undo["redoLabel"] = redo_stack_.empty() ? "" : redo_stack_.back().label;
    root["undo"] = std::move(undo);

    root["git"] = build_git_info_json();
    root["doubao"] = build_doubao_state_json();

    JsonValue chat = JsonValue::array();
    for (const auto& ch : chat_history_) {
        JsonValue item = JsonValue::object();
        item["role"] = ch.role;
        item["text"] = ch.text;
        item["reasoning"] = ch.reasoning;
        item["actionsJson"] = ch.actions_json;
        item["applied"] = ch.applied;
        chat.push_back(std::move(item));
    }
    root["chatHistory"] = std::move(chat);

    return root;
}

bool AppBackend::run_self_test() {
    auto check = [](bool ok, const char* expr) {
        if (!ok) {
            std::cerr << "[SELF-TEST FAIL] " << expr << "\n";
            return false;
        }
        return true;
    };

    auto tmp_dir = std::filesystem::temp_directory_path() / path_from_utf8("storygraph_win32自检_中文路径");
    std::filesystem::remove_all(tmp_dir);
    std::filesystem::create_directories(tmp_dir);

    // 0. Windows DPAPI 密钥加密/解密与明文迁移测试
    {
        std::string plain = "sk-test-中文密钥-123456!@#";
        std::string cipher = SecretStore::protect_utf8(plain);
        if (!check(SecretStore::is_protected(cipher) && cipher != plain, "dpapi protect prefixed")) return false;
        bool was_plain = true;
        std::string dec = SecretStore::unprotect_utf8(cipher, &was_plain);
        if (!check(!was_plain && dec == plain, "dpapi roundtrip")) return false;

        bool legacy_flag = false;
        std::string leg = SecretStore::unprotect_utf8("legacy-plain-key", &legacy_flag);
        if (!check(legacy_flag && leg == "legacy-plain-key", "dpapi legacy plaintext migration")) return false;
    }

    AppBackend backend;
    backend.usage_tracker_.set_storage_path(tmp_dir / "usage_stats.json");
    backend.usage_tracker_.clear_all();

    if (!check(!backend.is_dirty(), "initial demo project is clean")) return false;
    if (!check(backend.project_.blocks.size() >= 6, "demo blocks loaded")) return false;

    std::vector<std::string> emitted;
    backend.attach_ui(nullptr, [&](const std::string& json) { emitted.push_back(json); }, nullptr);

    backend.handle_web_message(R"({"type":"init"})");
    if (!check(!emitted.empty(), "init pushed state")) return false;

    // 1. 多模型协议解析（非流式 + SSE 流式增量）自检
    {
        std::string g_models = R"({"models":[
            {"name":"models/gemini-2.5-pro","displayName":"Gemini 2.5 Pro","supportedGenerationMethods":["generateContent"],"thinking":true,"inputTokenLimit":1048576},
            {"name":"models/gemini-embedding-001","supportedGenerationMethods":["embedContent"]}
        ]})";
        auto gm = AiClient::parse_gemini_models_json(g_models);
        if (!check(gm.ok && gm.models.size() == 1 && gm.models[0].id == "gemini-2.5-pro" && gm.models[0].supports_thinking, "gemini models parse")) return false;

        std::string g_resp = R"({"candidates":[{"content":{"parts":[{"text":"推理草稿","thought":true},{"text":"正式章节正文"}]}}],"usageMetadata":{"promptTokenCount":1000,"candidatesTokenCount":250,"thoughtsTokenCount":120,"cachedContentTokenCount":800}})";
        auto gr = AiClient::parse_gemini_generate_response(g_resp);
        if (!check(gr.ok && gr.reasoning_content == "推理草稿" && gr.content == "正式章节正文", "gemini thought/text split")) return false;
        if (!check(gr.usage.cache_supported && gr.usage.cache_read_tokens == 800 && gr.usage.thinking_tokens == 120, "gemini usage & cache")) return false;

        ChatCompletionResult g_acc;
        StreamDelta d;
        if (!check(AiClient::consume_gemini_sse_line(R"(data: {"candidates":[{"content":{"parts":[{"text":"推演","thought":true},{"text":"夜风"}]}}],"usageMetadata":{"promptTokenCount":100,"candidatesTokenCount":12,"cachedContentTokenCount":80}})", g_acc, d) &&
                   d.reasoning_delta == "推演" && d.text_delta == "夜风" && g_acc.usage.cache_read_tokens == 80,
                   "gemini SSE parse")) {
            return false;
        }
    }

    {
        std::string c_models = R"({"data":[{"id":"claude-sonnet-4-5","display_name":"Claude Sonnet 4.5"},{"id":"claude-3-5-haiku-20241022","display_name":"Claude 3.5 Haiku"}]})";
        auto cm = AiClient::parse_anthropic_models_json(c_models);
        if (!check(cm.ok && cm.models.size() == 2 && cm.models[0].supports_thinking && !cm.models[1].supports_thinking, "claude thinking detect")) return false;

        std::string c_resp = R"({"content":[{"type":"thinking","thinking":"人物动机推演"},{"type":"text","text":"夜雾渐浓。"}],"usage":{"input_tokens":100,"cache_read_input_tokens":600,"cache_creation_input_tokens":300,"output_tokens":180}})";
        auto cr = AiClient::parse_anthropic_message_response(c_resp);
        if (!check(cr.ok && cr.reasoning_content == "人物动机推演" && cr.content == "夜雾渐浓。", "claude thinking/text split")) return false;
        if (!check(cr.usage.cache_supported && cr.usage.input_tokens == 1000 && cr.usage.cache_read_tokens == 600 && cr.usage.cache_write_tokens == 300, "claude cache total input denom")) return false;

        ChatCompletionResult c_acc;
        StreamDelta d;
        AiClient::consume_anthropic_sse_line(R"(data: {"type":"message_start","message":{"usage":{"input_tokens":50,"cache_read_input_tokens":400,"cache_creation_input_tokens":50}}})", c_acc, d);
        AiClient::consume_anthropic_sse_line(R"(data: {"type":"content_block_delta","delta":{"type":"thinking_delta","thinking":"伏笔"}})", c_acc, d);
        if (!check(d.reasoning_delta == "伏笔", "claude SSE thinking_delta")) return false;
        AiClient::consume_anthropic_sse_line(R"(data: {"type":"content_block_delta","delta":{"type":"text_delta","text":"钟声响起。"}})", c_acc, d);
        AiClient::consume_anthropic_sse_line(R"(data: {"type":"message_delta","usage":{"output_tokens":42}})", c_acc, d);
        if (!check(c_acc.content == "钟声响起。" && c_acc.usage.input_tokens == 500 && c_acc.usage.cache_read_tokens == 400 && c_acc.usage.output_tokens == 42, "claude SSE usage & content")) return false;
    }

    {
        std::string q_resp = R"({"choices":[{"message":{"content":"通义正文","reasoning_content":"千问思考"}}],"usage":{"prompt_tokens":500,"completion_tokens":200,"prompt_tokens_details":{"cached_tokens":250},"completion_tokens_details":{"reasoning_tokens":80}}})";
        auto qr = AiClient::parse_openai_compatible_response("qwen", q_resp);
        if (!check(qr.ok && qr.reasoning_content == "千问思考" && qr.usage.cache_supported && qr.usage.cache_read_tokens == 250 && qr.usage.thinking_tokens == 80, "qwen reasoning & cache")) return false;

        ChatCompletionResult o_acc;
        StreamDelta d;
        AiClient::consume_openai_sse_line("deepseek", R"(data: {"choices":[{"delta":{"reasoning_content":"推敲"}}]})", o_acc, d);
        if (!check(d.reasoning_delta == "推敲", "openai SSE reasoning")) return false;
        AiClient::consume_openai_sse_line("deepseek", R"(data: {"choices":[{"delta":{"content":"海风吹过。"}}]})", o_acc, d);
        AiClient::consume_openai_sse_line("deepseek", R"(data: {"choices":[],"usage":{"prompt_tokens":300,"completion_tokens":30,"prompt_cache_hit_tokens":180}})", o_acc, d);
        if (!check(o_acc.content == "海风吹过。" && o_acc.usage.cache_supported && o_acc.usage.cache_read_tokens == 180, "openai SSE usage & cache")) return false;

        // DeepSeek 思考等级能力识别与请求参数自检 (v0.2.3)
        auto ds_cap = AiClient::infer_model_capability("deepseek", "deepseek-flash");
        if (!check(ds_cap.supports_thinking && ds_cap.thinking_protocol == "deepseek_thinking" && ds_cap.thinking_levels.size() == 5, "deepseek-flash thinking levels")) return false;
        auto ds_pro_cap = AiClient::infer_model_capability("deepseek", "deepseek-v4-pro");
        if (!check(ds_pro_cap.supports_thinking && ds_pro_cap.thinking_protocol == "deepseek_thinking", "deepseek-v4-pro thinking protocol")) return false;

        ChatCompletionRequest ds_req;
        ds_req.profile = ProviderProfile::default_for("deepseek");
        ds_req.profile.api_key = "sk-selftest";
        ds_req.messages = {{"user", "hi"}};
        ds_req.max_output_tokens = 16;

        ds_req.profile.thinking_level = "off";
        JsonValue j_off = JsonValue::parse(AiClient::build_request_body_json(ds_req, false));
        if (!check(j_off.at_or_null("thinking").at_or_null("type").as_string() == "disabled" &&
                   !j_off.contains("reasoning_effort") && j_off.contains("temperature") &&
                   j_off.at_or_null("max_tokens").as_int(0) == 16, "deepseek thinking off payload")) return false;

        ds_req.profile.thinking_level = "max";
        JsonValue j_max = JsonValue::parse(AiClient::build_request_body_json(ds_req, false));
        if (!check(j_max.at_or_null("thinking").at_or_null("type").as_string() == "enabled" &&
                   j_max.at_or_null("reasoning_effort").as_string() == "max" &&
                   !j_max.contains("temperature") &&
                   j_max.at_or_null("max_tokens").as_int(0) >= 512, "deepseek thinking max payload")) return false;
    }

    // 2. 候选稿非破坏审阅 + 撤销/重做 + 全局搜索自检
    {
        std::string orig_s1 = backend.project_.blocks["blk_s1"].content;
        BlockCandidate cand;
        cand.block_id = "blk_s1";
        cand.mode = "rewrite_selection";
        cand.old_content = orig_s1;
        cand.candidate_content = "重写后的完整段落内容";
        backend.pending_candidates_["blk_s1"] = cand;
        if (!check(backend.accept_candidate("blk_s1", "replace", false), "accept candidate")) return false;
        if (!check(backend.project_.blocks["blk_s1"].content == "重写后的完整段落内容", "candidate applied")) return false;
        if (!check(backend.perform_undo() && backend.project_.blocks["blk_s1"].content == orig_s1, "undo restored content")) return false;
        if (!check(backend.perform_redo() && backend.project_.blocks["blk_s1"].content == "重写后的完整段落内容", "redo reapplied content")) return false;
        backend.perform_undo();

        size_t before_del = backend.project_.blocks.size();
        backend.handle_web_message(R"({"type":"delete_block","id":"blk_ch1"})");
        if (!check(backend.project_.blocks.size() < before_del, "delete block ch1")) return false;
        if (!check(backend.perform_undo() && backend.project_.blocks.size() == before_del, "undo restored deleted subtree")) return false;

        auto sh1 = backend.search_project("焦黑", "blocks");
        auto sh2 = backend.search_project("黄铜罗盘", "characters");
        auto sh3 = backend.search_project("航海日志", "locations");
        auto sh4 = backend.search_project("发热蜂鸣", "settings");
        if (!check(!sh1.empty() && !sh2.empty() && !sh3.empty() && !sh4.empty(), "global search hits all 4 domains")) return false;

        size_t before_set = backend.project_.settings.size();
        backend.handle_web_message(
            R"({"type":"create_setting","kind":"item","name":"秘银怀表","category":"关键道具","functionSummary":"可倒流三秒钟指针","holderIds":["char_su"],"holderNotes":"苏衡珍藏","description":"内部刻有沉船经纬度"})");
        if (!check(backend.project_.settings.size() == before_set + 1, "create_setting added item")) return false;
        if (!check(backend.perform_undo() && backend.project_.settings.size() == before_set, "undo create_setting")) return false;
        if (!check(backend.perform_redo() && backend.project_.settings.size() == before_set + 1, "redo create_setting")) return false;
    }

    // 2b. AI + 人工双轨撰写/总结、候选路由与全局搜索自检
    {
        backend.handle_web_message(
            R"({"type":"update_block","id":"blk_s2","humanContent":"手写二稿：潮湿苔藓贴着石壁向上蔓延。","humanSummary":"人工总结：林砚潜入灯塔暗门。","contentMode":"merge","summaryMode":"human_first"})");
        const auto& s2_blk = backend.project_.blocks.at("blk_s2");
        if (!check(s2_blk.human_content.find("手写二稿") != std::string::npos &&
                   s2_blk.human_summary.find("人工总结") != std::string::npos &&
                   s2_blk.content_mode == "merge" &&
                   s2_blk.effective_content().find("手写二稿") != std::string::npos &&
                   s2_blk.effective_summary().find("人工总结") != std::string::npos,
                   "hybrid update_block & effective resolution")) {
            return false;
        }

        auto hs_c = backend.search_project("手写二稿", "blocks");
        auto hs_s = backend.search_project("人工总结", "blocks");
        if (!check(!hs_c.empty() && hs_c[0].field == "human_content" &&
                   !hs_s.empty() && hs_s[0].field == "human_summary",
                   "global search hits human_content & human_summary")) {
            return false;
        }

        // Candidate routed to human_content must leave AI content untouched
        std::string ai_before = backend.project_.blocks.at("blk_s1").content;
        BlockCandidate hcand;
        hcand.block_id = "blk_s1";
        hcand.mode = "continue_human";
        hcand.target_field = "human_content";
        hcand.new_selection = "续写段落";
        hcand.candidate_content = "人工首段\n\n续写段落";
        backend.pending_candidates_["blk_s1"] = hcand;
        if (!check(backend.accept_candidate("blk_s1", "replace", false), "accept human candidate")) return false;
        if (!check(backend.project_.blocks.at("blk_s1").human_content == "人工首段\n\n续写段落" &&
                   backend.project_.blocks.at("blk_s1").content == ai_before,
                   "human candidate did not overwrite AI content")) {
            return false;
        }

        // One-click transfer AI -> Human + Undo/Redo
        if (!check(backend.handle_hybrid_transfer("blk_s1", "ai_to_human_replace"), "hybrid transfer ai->human")) return false;
        if (!check(backend.project_.blocks.at("blk_s1").human_content == ai_before, "transfer copied AI content to human")) return false;
        if (!check(backend.perform_undo() &&
                   backend.project_.blocks.at("blk_s1").human_content == "人工首段\n\n续写段落",
                   "undo restored previous human_content after transfer")) {
            return false;
        }
        if (!check(backend.perform_redo() &&
                   backend.project_.blocks.at("blk_s1").human_content == ai_before,
                   "redo reapplied transfer")) {
            return false;
        }
    }

    // 3. 分模型流量计、PKCE 与工作区保存/Git/导出自检
    {
        auto c_g3 = AiClient::infer_model_capability("gemini", "gemini-3-pro");
        auto c_q3 = AiClient::infer_model_capability("qwen", "qwen3-235b-a22b");
        if (!check(c_g3.supports_thinking && c_q3.supports_thinking, "thinking infer")) return false;

        std::string verifier = OAuthClient::generate_code_verifier();
        std::string challenge = OAuthClient::compute_code_challenge_s256(verifier);
        if (!check(verifier.size() >= 43 && challenge.size() == 43, "PKCE S256 generation")) return false;

        TokenUsageMetrics u1{true, 1000, 200, 50, true, 600, 100, 420};
        TokenUsageMetrics u2{true, 400, 120, 0, false, 0, 0, 310};
        backend.usage_tracker_.record("claude", "claude-sonnet-4-5", "续写正文", u1);
        backend.usage_tracker_.record("custom", "local-llama", "剧情讨论", u2);

        UsageTracker reloaded;
        reloaded.set_storage_path(tmp_dir / "usage_stats.json");
        if (!check(reloaded.load() && reloaded.models().size() == 2, "usage tracker reload 2 models")) return false;
        std::string csv_err;
        if (!check(reloaded.export_csv(tmp_dir / path_from_utf8("流量账单_自检.csv"), &csv_err), "export usage csv")) return false;
    }

    backend.handle_web_message(
        R"({"type":"create_block","title":"自检子块","parentId":"blk_ch1","locationId":"loc_tower","characterIds":["char_lin"],"timelineLabel":"深夜","timelineOrder":15,"prompt":"重点检查 @blk_s1:full","initialEdges":[{"targetBlockId":"blk_s2","direction":"from_other","label":"测试支线","color":"#10B981","directed":true}]})");
    if (!check(backend.is_dirty(), "dirty after create_block")) return false;

    std::string created_id = backend.selected_block_id_;
    auto ctx = ContextCompiler::compile_for_block(backend.project_, created_id);
    if (!check(ctx.full_detail_ids.size() == 1 && ctx.full_detail_ids[0] == "blk_s1", "compiled full detail")) return false;

    std::string reply = "建议：\n```json\n{\"actions\":[{\"action\":\"create_character\",\"name\":\"测试角色\",\"role\":\"船长\",\"profile\":\"知情人\"},{\"action\":\"create_location\",\"name\":\"暗礁灯台\",\"description\":\"海角南侧\",\"map_x\":600,\"map_y\":320},{\"action\":\"create_block\",\"title\":\"AI建块\",\"connect_from_id\":\"blk_ch2\",\"edge_label\":\"AI主线\"}]}\n```";
    std::string extracted = AppBackend::extract_actions_json_from_reply(reply);
    std::string report;
    if (!check(!extracted.empty() && backend.apply_actions_json(extracted, &report), "apply AI actions")) return false;

    std::string tmp_utf8 = path_to_utf8(tmp_dir);
    if (!check(backend.save_workspace_dir(tmp_utf8, false), "save chinese workspace")) return false;
    if (!check(!backend.is_dirty(), "clean after save")) return false;

    GitManager gm(tmp_dir);
    std::string git_out;
    if (!check(gm.init_repo(&git_out) && gm.snapshot("自检初始快照", &git_out), "git init & snapshot")) return false;
    if (!check(gm.create_and_switch_branch("ending-alpha", &git_out), "git create branch")) return false;

    AppBackend reopened;
    if (!check(reopened.open_workspace_dir(tmp_utf8, false), "reopen chinese workspace")) return false;
    if (!check(reopened.project_.blocks.size() == backend.project_.blocks.size(), "blocks count preserved")) return false;

    std::string err;
    if (!check(Exporter::export_markdown_file(reopened.project_, tmp_dir / path_from_utf8("自检导出.md"), true, &err), "export md")) return false;
    if (!check(Exporter::export_plain_text_file(reopened.project_, tmp_dir / path_from_utf8("自检导出.txt"), &err), "export txt")) return false;

    std::filesystem::remove_all(tmp_dir);
    std::cout << "[PASS] StoryGraphStudio v0.2 win32 backend self-test passed!\n";
    return true;
}

} // namespace storygraph::win32
