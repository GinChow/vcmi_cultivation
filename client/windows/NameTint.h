/*
 * NameTint.h, part of VCMI engine
 *
 * Authors: listed in file AUTHORS in main folder
 *
 * License: GNU General Public License v2.0 or later
 * Full text of license available in license.txt file, in main folder
 *
 */
#pragma once

/// 提示文字里的英雄名、资源名、境界名各上一种颜色（2026-12-16）。
/// 颜色写在模组的 config/widgets/nameTints.json："palettes" 下每套三种颜色（"hero"、"resource"、"realm"，六位十六进制），
/// "plain" 列出含有这些名字、但说的是别的东西的词（灵矿脉、金丹阁……），整词跳过
namespace NameTint
{
	/// 给 text 里的名字加上 {#RRGGBB|名字} 标记。palette 是配色的键；为空或没有这一套时原样返回。
	/// 已经在 {} 里的字不动（高亮标记不能嵌套）
	std::string apply(const std::string & palette, const std::string & text);
}
