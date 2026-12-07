// Copyright 2026 Prosophor Contributors
// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <cstddef>
#include <string>

namespace prosophor {
namespace browser_js {

/// 规范化用户输入的 URL：显式 scheme 原样保留（http/https/file/about/data/chrome 等），
/// 以 "//" 开头补 "https:"，其余补 "https://"。首尾空白被裁剪，空输入返回空。
std::string NormalizeUrl(const std::string& raw_url);

/// 把任意字符串编码成 JS 字符串字面量（JSON dump，双引号包裹）。
/// 单/双引号、反斜杠、换行、中文均可安全嵌入脚本。
std::string JsonStringLiteral(const std::string& value);

/// 读取页面内容：selector 为空读 body 纯文本 / documentElement.outerHTML；
/// 否则读元素的 innerText 或 innerHTML。返回 {found, value}。
std::string BuildGetContentExpression(const std::string& selector, bool html);

/// 定位可点击元素（selector 优先，未找到时按可见文本兜底扫描）并返回元素中心坐标
/// 与元信息：{found, visible, x, y, tag, text}。
std::string BuildClickExpression(const std::string& selector, const std::string& text);

/// 聚焦表单控件，返回 {found, editable, tag}。
std::string BuildFocusExpression(const std::string& selector);

/// 清空输入框（native value setter + input/change 事件，React 受控组件可感知）。
std::string BuildClearExpression(const std::string& selector);

/// 直接向输入框写值（Input.insertText 不可用时的兜底）。
std::string BuildSetValueExpression(const std::string& selector, const std::string& text);

/// selector 是否存在于当前文档，返回 bool。
std::string BuildSelectorExistsExpression(const std::string& selector);

/// 在当前文档写入导航标记（用于判断新文档是否已提交）。
std::string BuildSetNavigationMarkerExpression(const std::string& marker);

/// 读取导航状态：{marker, ready, url, title}；marker 为 undefined 表示新文档已提交。
std::string BuildNavigationStateExpression();

/// 按 UTF-8 码点边界截断到 max_chars 个字符（不会截出半个多字节字符）。
std::string TruncateUtf8(const std::string& text, size_t max_chars);

/// UTF-8 码点数量（字符数，不是字节数）。
size_t Utf8Length(const std::string& text);

}  // namespace browser_js
}  // namespace prosophor
