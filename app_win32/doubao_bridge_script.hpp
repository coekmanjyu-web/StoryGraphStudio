#pragma once

#include "ai_client.hpp"

#include <sstream>
#include <string>

namespace storygraph::win32 {

// 注入到豆包网页版 (https://www.doubao.com/chat/) 的原生 DOM 桥接脚本：
// 1. 定时上报输入框就绪状态、当前对话标题/URL 与生成状态
// 2. 自动向 React 受控输入框写入 Prompt 并触发发送（兼容 textarea 与 contenteditable）
// 3. 实时监听最新助手回复（分离深度思考过程与正文），流式回传 C++ 后端并检测生成结束
// 4. 支持手动停止与一键兜底抓取最新回复
inline constexpr const char* kDoubaoBridgeInitScript = R"SGJS(
(() => {
  if (window.__sgDoubaoInstalled) return;
  window.__sgDoubaoInstalled = true;

  const isDoubaoHost = () => {
    try {
      const h = (location.hostname || '').toLowerCase();
      return h.includes('doubao.com');
    } catch (_) {
      return false;
    }
  };

  const postToHost = (payload) => {
    try {
      if (window.chrome && window.chrome.webview) {
        window.chrome.webview.postMessage(payload);
      }
    } catch (_) {}
  };

  const isVisible = (el) => {
    if (!el || !el.isConnected) return false;
    const style = window.getComputedStyle(el);
    if (!style || style.display === 'none' || style.visibility === 'hidden' || Number(style.opacity) === 0) {
      return false;
    }
    const r = el.getBoundingClientRect();
    return r.width > 4 && r.height > 4;
  };

  const findInput = () => {
    const selectors = [
      'textarea[data-testid="chat_input_input"]',
      '[data-testid="chat_input_input"] textarea',
      '[data-testid="chat_input_input"][contenteditable="true"]',
      '[data-testid="chat_input"] textarea',
      'textarea.semi-input-textarea',
      'div[contenteditable="true"][role="textbox"]',
      'div[contenteditable="true"][data-testid*="input"]'
    ];
    for (const sel of selectors) {
      const list = document.querySelectorAll(sel);
      for (const el of list) {
        if (isVisible(el)) return el;
      }
    }
    const textareas = Array.from(document.querySelectorAll('textarea')).filter(isVisible);
    if (textareas.length) {
      textareas.sort((a, b) => b.getBoundingClientRect().bottom - a.getBoundingClientRect().bottom);
      return textareas[0];
    }
    return null;
  };

  const findSendButton = () => {
    const selectors = [
      '[data-testid="chat_input_send_button"]',
      'button[data-testid="chat_input_send_button"]',
      'button[data-testid*="send_button"]',
      'div[role="button"][data-testid*="send"]',
      'button[aria-label*="发送"]',
      'div[role="button"][aria-label*="发送"]'
    ];
    for (const sel of selectors) {
      const el = document.querySelector(sel);
      if (el && isVisible(el)) return el;
    }
    return null;
  };

  const findStopButton = () => {
    const selectors = [
      '[data-testid="chat_input_local_break_button"]',
      '[data-testid*="break_button"]',
      '[data-testid*="stop_button"]',
      'button[data-testid*="stop"]',
      'button[aria-label*="停止"]',
      'div[role="button"][aria-label*="停止"]',
      'button[aria-label*="中止"]'
    ];
    for (const sel of selectors) {
      const list = document.querySelectorAll(sel);
      for (const el of list) {
        if (isVisible(el)) return el;
      }
    }
    return null;
  };

  const getAssistantMessageNodes = () => {
    let nodes = Array.from(document.querySelectorAll('[data-testid="receive_message"]')).filter(isVisible);
    if (nodes.length) return nodes;

    nodes = Array.from(document.querySelectorAll('[data-testid="union_message"]')).filter((u) => {
      if (!isVisible(u)) return false;
      if (u.querySelector('[data-testid="send_message"]')) return false;
      return !!u.querySelector('[data-testid="message_text_content"]');
    });
    if (nodes.length) return nodes;

    nodes = Array.from(document.querySelectorAll('[data-testid="message_text_content"]')).filter((el) => {
      if (!isVisible(el)) return false;
      return !el.closest('[data-testid="send_message"]');
    });
    if (nodes.length) return nodes;

    return Array.from(document.querySelectorAll('.markdown-body, [class*="receive-message"], [class*="assistant-message"]')).filter((el) => {
      if (!isVisible(el)) return false;
      return !el.closest('[data-testid="send_message"]');
    });
  };

  const cleanText = (s) => String(s || '').replace(/\r\n/g, '\n').replace(/\u200B/g, '').trim();

  const extractMessageParts = (node) => {
    if (!node) return { text: '', reasoning: '' };

    const thinkSelectors = [
      '[data-testid*="think"]',
      '[data-testid*="reason"]',
      '[class*="think-content"]',
      '[class*="thought-content"]',
      '[class*="reasoning-content"]'
    ];
    let reasoningParts = [];
    for (const sel of thinkSelectors) {
      const found = node.querySelectorAll(sel);
      if (found.length) {
        found.forEach((f) => {
          const t = cleanText(f.innerText);
          if (t) reasoningParts.push(t);
        });
        if (reasoningParts.length) break;
      }
    }

    const contentNodes = Array.from(node.querySelectorAll('[data-testid="message_text_content"]')).filter((el) => {
      for (const sel of thinkSelectors) {
        if (el.closest(sel)) return false;
      }
      return true;
    });

    let mainText = '';
    if (contentNodes.length) {
      mainText = contentNodes.map((el) => cleanText(el.innerText)).filter(Boolean).join('\n\n');
    } else if (node.matches && node.matches('[data-testid="message_text_content"]')) {
      mainText = cleanText(node.innerText);
    } else {
      const clone = node.cloneNode(true);
      const removeSelectors = [
        ...thinkSelectors,
        'button',
        '[role="button"]',
        '[data-testid*="action"]',
        '[data-testid*="toolbar"]',
        '[data-testid*="suggest"]',
        '[class*="suggest"]',
        '[class*="feedback"]'
      ];
      for (const sel of removeSelectors) {
        try {
          clone.querySelectorAll(sel).forEach((x) => x.remove());
        } catch (_) {}
      }
      mainText = cleanText(clone.innerText);
    }

    return {
      text: mainText,
      reasoning: reasoningParts.join('\n')
    };
  };

  const setInputValue = (el, text) => {
    el.focus();
    const tag = (el.tagName || '').toUpperCase();
    if (tag === 'TEXTAREA' || tag === 'INPUT') {
      const proto = tag === 'TEXTAREA' ? window.HTMLTextAreaElement.prototype : window.HTMLInputElement.prototype;
      const desc = Object.getOwnPropertyDescriptor(proto, 'value');
      if (desc && desc.set) {
        desc.set.call(el, text);
      } else {
        el.value = text;
      }
      try {
        el.dispatchEvent(new InputEvent('input', { bubbles: true, cancelable: true, inputType: 'insertText', data: text }));
      } catch (_) {
        el.dispatchEvent(new Event('input', { bubbles: true }));
      }
      el.dispatchEvent(new Event('change', { bubbles: true }));
    } else {
      try {
        const range = document.createRange();
        range.selectNodeContents(el);
        const sel = window.getSelection();
        sel.removeAllRanges();
        sel.addRange(range);
        if (!document.execCommand('insertText', false, text)) {
          el.textContent = text;
        }
      } catch (_) {
        el.textContent = text;
      }
      try {
        el.dispatchEvent(new InputEvent('input', { bubbles: true, cancelable: true, inputType: 'insertText', data: text }));
      } catch (_) {
        el.dispatchEvent(new Event('input', { bubbles: true }));
      }
    }
  };

  const triggerSend = (inputEl) => {
    const btn = findSendButton();
    if (btn && !btn.disabled && btn.getAttribute('aria-disabled') !== 'true') {
      btn.click();
      return true;
    }
    if (inputEl) {
      inputEl.focus();
      const evInit = { key: 'Enter', code: 'Enter', keyCode: 13, which: 13, shiftKey: false, bubbles: true, cancelable: true };
      inputEl.dispatchEvent(new KeyboardEvent('keydown', evInit));
      inputEl.dispatchEvent(new KeyboardEvent('keypress', evInit));
      inputEl.dispatchEvent(new KeyboardEvent('keyup', evInit));
      return true;
    }
    return false;
  };

  let activeTask = null;

  const stopActiveWatcher = () => {
    if (!activeTask) return;
    if (activeTask.pollTimer) clearInterval(activeTask.pollTimer);
    if (activeTask.observer) {
      try { activeTask.observer.disconnect(); } catch (_) {}
    }
    activeTask = null;
  };

  const readLatestAssistant = () => {
    const nodes = getAssistantMessageNodes();
    if (!nodes.length) return { count: 0, text: '', reasoning: '' };
    const last = nodes[nodes.length - 1];
    const parts = extractMessageParts(last);
    return { count: nodes.length, text: parts.text, reasoning: parts.reasoning };
  };

  const evaluateActiveTask = () => {
    if (!activeTask) return;
    const task = activeTask;
    const now = Date.now();
    const stopBtn = findStopButton();
    const generating = !!stopBtn;
    if (generating) task.sawGenerating = true;

    const latest = readLatestAssistant();
    const isNewMsg =
      (latest.count > task.baselineCount) ||
      (latest.count > 0 && (latest.text !== task.baselineLastText || latest.reasoning !== task.baselineLastReasoning) && (task.sawGenerating || now - task.startedAt > 600));

    if (isNewMsg && (latest.text.length > 0 || latest.reasoning.length > 0)) {
      if (latest.text !== task.lastText || latest.reasoning !== task.lastReasoning) {
        task.lastText = latest.text;
        task.lastReasoning = latest.reasoning;
        task.lastChangeAt = now;
        task.hasOutput = true;
        postToHost({
          type: 'doubao_progress',
          reqId: task.reqId,
          text: task.lastText,
          reasoning: task.lastReasoning
        });
      }
    }

    const quietMs = now - task.lastChangeAt;
    const doneQuietThreshold = task.sawGenerating ? 1800 : 3200;
    if (task.hasOutput && !generating && quietMs >= doneQuietThreshold) {
      const donePayload = {
        type: 'doubao_done',
        reqId: task.reqId,
        text: task.lastText,
        reasoning: task.lastReasoning
      };
      stopActiveWatcher();
      postToHost(donePayload);
      return;
    }

    if (now - task.startedAt > 240000) {
      const finalText = task.lastText;
      const finalReason = task.lastReasoning;
      const reqId = task.reqId;
      stopActiveWatcher();
      if (finalText) {
        postToHost({ type: 'doubao_done', reqId, text: finalText, reasoning: finalReason });
      } else {
        postToHost({
          type: 'doubao_error',
          reqId,
          error: '等待豆包网页回复超时，请检查右侧豆包是否已登录或触发了验证弹窗。'
        });
      }
    }
  };

  const sendPrompt = (reqId, promptText) => {
    stopActiveWatcher();
    if (!isDoubaoHost()) {
      postToHost({
        type: 'doubao_error',
        reqId,
        error: '当前内置浏览器未停留在豆包对话页（doubao.com），请先点「新对话」或返回豆包首页。'
      });
      return;
    }
    const inputEl = findInput();
    if (!inputEl) {
      postToHost({
        type: 'doubao_error',
        reqId,
        error: '未检测到豆包网页输入框，请先在右侧内置浏览器中完成豆包登录并进入对话界面。'
      });
      return;
    }

    const baseline = readLatestAssistant();
    setInputValue(inputEl, promptText);

    const now = Date.now();
    activeTask = {
      reqId,
      baselineCount: baseline.count,
      baselineLastText: baseline.text,
      baselineLastReasoning: baseline.reasoning,
      lastText: '',
      lastReasoning: '',
      hasOutput: false,
      sawGenerating: false,
      startedAt: now,
      lastChangeAt: now,
      pollTimer: null,
      observer: null
    };

    setTimeout(() => {
      if (!activeTask || activeTask.reqId !== reqId) return;
      const currentInput = findInput() || inputEl;
      triggerSend(currentInput);

      // 兜底二次确认发送（某些情况下 React 状态更新稍慢）
      setTimeout(() => {
        if (!activeTask || activeTask.reqId !== reqId) return;
        const inp = findInput();
        const curVal = inp ? ((inp.tagName === 'TEXTAREA' || inp.tagName === 'INPUT') ? inp.value : inp.innerText) : '';
        if (curVal && curVal.trim().length > 0 && curVal.trim() === String(promptText).trim()) {
          triggerSend(inp);
        }
      }, 360);

      activeTask.pollTimer = setInterval(evaluateActiveTask, 180);
      try {
        activeTask.observer = new MutationObserver(() => evaluateActiveTask());
        activeTask.observer.observe(document.body, { childList: true, subtree: true, characterData: true });
      } catch (_) {}
    }, 180);
  };

  const cancelTask = (reqId) => {
    const stopBtn = findStopButton();
    if (stopBtn) {
      try { stopBtn.click(); } catch (_) {}
    }
    if (activeTask && (!reqId || activeTask.reqId === reqId)) {
      const payload = {
        type: 'doubao_cancelled',
        reqId: activeTask.reqId,
        text: activeTask.lastText,
        reasoning: activeTask.lastReasoning
      };
      stopActiveWatcher();
      postToHost(payload);
    }
  };

  const captureLatest = () => {
    const latest = readLatestAssistant();
    if (!latest.text && !latest.reasoning) {
      postToHost({
        type: 'doubao_manual_capture',
        ok: false,
        error: '当前豆包对话页尚未检测到可抓取的助手回复。',
        text: '',
        reasoning: '',
        url: location.href,
        title: document.title || ''
      });
      return;
    }
    if (activeTask) {
      const reqId = activeTask.reqId;
      stopActiveWatcher();
      postToHost({
        type: 'doubao_done',
        reqId,
        text: latest.text,
        reasoning: latest.reasoning
      });
      return;
    }
    postToHost({
      type: 'doubao_manual_capture',
      ok: true,
      text: latest.text,
      reasoning: latest.reasoning,
      url: location.href,
      title: document.title || ''
    });
  };

  window.__sgDoubao = {
    sendPrompt,
    cancel: cancelTask,
    captureLatest,
    getStatus: () => ({
      ready: isDoubaoHost() && !!findInput(),
      generating: !!findStopButton(),
      url: location.href,
      title: document.title || '',
      messageCount: getAssistantMessageNodes().length
    })
  };

  let lastStatusSig = '';
  const reportStatus = (force) => {
    const st = window.__sgDoubao.getStatus();
    const sig = `${st.ready}|${st.generating}|${st.url}|${st.title}|${st.messageCount}`;
    if (force || sig !== lastStatusSig) {
      lastStatusSig = sig;
      postToHost({ type: 'doubao_status', ...st });
    }
  };

  setInterval(() => reportStatus(false), 1200);
  window.addEventListener('load', () => setTimeout(() => reportStatus(true), 400));
  setTimeout(() => reportStatus(true), 300);
})();
)SGJS";

// 将结构化的 ChatCompletionRequest 合并为适合豆包网页版单输入框发送的清晰中文协作提示词
inline std::string build_doubao_web_prompt(const ChatCompletionRequest& req) {
    std::ostringstream oss;
    std::string sys_text;
    std::vector<ChatMessage> turns;
    for (const auto& m : req.messages) {
        if (m.role == "system") {
            if (!sys_text.empty()) sys_text += "\n";
            sys_text += m.content;
        } else {
            turns.push_back(m);
        }
    }

    if (!sys_text.empty()) {
        oss << "【协作角色与输出要求】\n" << sys_text << "\n\n";
    }
    if (!req.cacheable_context.empty()) {
        oss << "【小说图谱上下文】\n" << req.cacheable_context << "\n\n";
    }
    if (turns.size() == 1) {
        oss << "【本次任务】\n" << turns.front().content;
    } else if (turns.size() > 1) {
        oss << "【近期协作对话】\n";
        for (size_t i = 0; i + 1 < turns.size(); ++i) {
            oss << (turns[i].role == "user" ? "作者：" : "助手：") << turns[i].content << "\n\n";
        }
        oss << "【本次最新指令】\n" << turns.back().content;
    }
    return oss.str();
}

} // namespace storygraph::win32
