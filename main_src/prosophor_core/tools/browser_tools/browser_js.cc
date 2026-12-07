// Copyright 2026 Prosophor Contributors
// SPDX-License-Identifier: Apache-2.0

#include "tools/browser_tools/browser_js.h"

#include <cctype>

#include <nlohmann/json.hpp>

namespace prosophor {
namespace browser_js {

namespace {

std::string TrimWhitespace(const std::string& text) {
    size_t begin = 0;
    size_t end = text.size();
    while (begin < end && std::isspace(static_cast<unsigned char>(text[begin]))) ++begin;
    while (end > begin && std::isspace(static_cast<unsigned char>(text[end - 1]))) --end;
    return text.substr(begin, end - begin);
}

bool HasPrefixIgnoreCase(const std::string& text, const std::string& prefix) {
    if (text.size() < prefix.size()) return false;
    for (size_t i = 0; i < prefix.size(); ++i) {
        if (std::tolower(static_cast<unsigned char>(text[i])) !=
            std::tolower(static_cast<unsigned char>(prefix[i]))) {
            return false;
        }
    }
    return true;
}

bool HasExplicitScheme(const std::string& url) {
    static const char* scheme_prefixes[] = {
        "http://", "https://", "file://", "ftp://", "ws://", "wss://",
        "about:", "data:", "chrome://", "edge://", "view-source:",
    };
    for (const char* prefix : scheme_prefixes) {
        if (HasPrefixIgnoreCase(url, prefix)) return true;
    }
    return false;
}

}  // namespace

std::string NormalizeUrl(const std::string& raw_url) {
    std::string url = TrimWhitespace(raw_url);
    if (url.empty()) return url;
    if (HasExplicitScheme(url)) return url;
    if (url.rfind("//", 0) == 0) return "https:" + url;
    return "https://" + url;
}

std::string JsonStringLiteral(const std::string& value) {
    return nlohmann::json(value).dump();
}

std::string BuildGetContentExpression(const std::string& selector, bool html) {
    std::string expr = "(() => {";
    if (selector.empty()) {
        expr += html
                    ? " return {found:true, value: document.documentElement"
                      " ? document.documentElement.outerHTML : ''};"
                    : " return {found:true, value: document.body"
                      " ? document.body.innerText : ''};";
    } else {
        expr += " const el = document.querySelector(" + JsonStringLiteral(selector) + ");";
        expr += " if (!el) return {found:false};";
        expr += html ? " return {found:true, value: el.innerHTML};"
                     : " return {found:true, value:"
                       " (el.innerText !== undefined ? el.innerText : (el.textContent || ''))};";
    }
    expr += " })()";
    return expr;
}

std::string BuildClickExpression(const std::string& selector, const std::string& text) {
    return "(() => {"
           "  const sel = " + JsonStringLiteral(selector) + ";"
           "  const txt = " + JsonStringLiteral(text) + ";"
           "  const norm = (s) => (s || '').replace(/\\s+/g, ' ').trim();"
           "  let el = null;"
           "  if (sel) {"
           "    try { el = document.querySelector(sel); }"
           "    catch (e) { return {found:false, error:'invalid_selector'}; }"
           "  }"
           "  if (!el && txt) {"
           "    const candidates = Array.from(document.querySelectorAll("
           "      'a,button,[role=\"button\"],input[type=\"submit\"],[onclick],label'))"
           "      .slice(0, 3000);"
           "    let exact = null;"
           "    let partial = null;"
           "    for (const c of candidates) {"
           "      const t = norm(c.innerText || c.value || c.textContent);"
           "      if (!t) continue;"
           "      if (t === txt) { exact = c; break; }"
           "      if (!partial && t.indexOf(txt) !== -1) partial = c;"
           "    }"
           "    el = exact || partial;"
           "  }"
           "  if (!el) return {found:false};"
           "  el.scrollIntoView({block:'center', inline:'center'});"
           "  const rect = el.getBoundingClientRect();"
           "  const style = window.getComputedStyle(el);"
           "  const label = norm(el.innerText || el.value || el.textContent).slice(0, 80);"
           "  if (rect.width < 1 || rect.height < 1 || style.visibility === 'hidden'"
           "      || style.display === 'none')"
           "    return {found:true, visible:false, tag: el.tagName, text: label};"
           "  return {found:true, visible:true,"
           "          x: rect.left + rect.width / 2, y: rect.top + rect.height / 2,"
           "          tag: el.tagName, text: label};"
           "})()";
}

std::string BuildFocusExpression(const std::string& selector) {
    return "(() => {"
           "  const el = document.querySelector(" + JsonStringLiteral(selector) + ");"
           "  if (!el) return {found:false, editable:false, tag:''};"
           "  const tag = (el.tagName || '').toLowerCase();"
           "  const editable = tag === 'input' || tag === 'textarea' || el.isContentEditable === true;"
           "  if (editable) { el.focus(); }"
           "  return {found:true, editable:editable, tag:tag};"
           "})()";
}

std::string BuildClearExpression(const std::string& selector) {
    return "(() => {"
           "  const el = document.querySelector(" + JsonStringLiteral(selector) + ");"
           "  if (!el) return {ok:false, error:'not_found'};"
           "  if (el.isContentEditable) {"
           "    el.textContent = '';"
           "  } else {"
           "    const proto = (el instanceof HTMLTextAreaElement)"
           "      ? HTMLTextAreaElement.prototype : HTMLInputElement.prototype;"
           "    const desc = Object.getOwnPropertyDescriptor(proto, 'value');"
           "    if (desc && desc.set) { desc.set.call(el, ''); } else { el.value = ''; }"
           "  }"
           "  el.dispatchEvent(new Event('input', {bubbles:true}));"
           "  el.dispatchEvent(new Event('change', {bubbles:true}));"
           "  return {ok:true};"
           "})()";
}

std::string BuildSetValueExpression(const std::string& selector, const std::string& text) {
    return "(() => {"
           "  const el = document.querySelector(" + JsonStringLiteral(selector) + ");"
           "  const value = " + JsonStringLiteral(text) + ";"
           "  if (!el) return {ok:false, error:'not_found'};"
           "  if (el.isContentEditable) {"
           "    el.textContent = value;"
           "  } else {"
           "    const proto = (el instanceof HTMLTextAreaElement)"
           "      ? HTMLTextAreaElement.prototype : HTMLInputElement.prototype;"
           "    const desc = Object.getOwnPropertyDescriptor(proto, 'value');"
           "    if (desc && desc.set) { desc.set.call(el, value); } else { el.value = value; }"
           "  }"
           "  el.dispatchEvent(new Event('input', {bubbles:true}));"
           "  el.dispatchEvent(new Event('change', {bubbles:true}));"
           "  return {ok:true};"
           "})()";
}

std::string BuildSelectorExistsExpression(const std::string& selector) {
    return "(() => { try { return !!document.querySelector(" +
           JsonStringLiteral(selector) + "); } catch (e) { return false; } })()";
}

std::string BuildSetNavigationMarkerExpression(const std::string& marker) {
    return "(() => { window.__prosophor_nav_marker = " + JsonStringLiteral(marker) +
           "; return true; })()";
}

std::string BuildNavigationStateExpression() {
    return "(() => ({"
           "  marker: (typeof window.__prosophor_nav_marker === 'undefined')"
           "    ? 'undefined' : String(window.__prosophor_nav_marker),"
           "  ready: document.readyState,"
           "  url: location.href,"
           "  title: document.title"
           "}))()";
}

size_t Utf8Length(const std::string& text) {
    size_t chars = 0;
    for (unsigned char c : text) {
        // 非续字节（不是 10xxxxxx）才是一个新码点的起点
        if ((c & 0xC0) != 0x80) ++chars;
    }
    return chars;
}

std::string TruncateUtf8(const std::string& text, size_t max_chars) {
    size_t chars = 0;
    size_t i = 0;
    while (i < text.size()) {
        if (chars == max_chars) return text.substr(0, i);
        unsigned char c = static_cast<unsigned char>(text[i]);
        size_t width = 1;
        if (c >= 0xF0) {
            width = 4;
        } else if (c >= 0xE0) {
            width = 3;
        } else if (c >= 0xC0) {
            width = 2;
        }
        if (i + width > text.size()) width = text.size() - i;  // 防御截断的残字节
        i += width;
        ++chars;
    }
    return text;
}

}  // namespace browser_js
}  // namespace prosophor
