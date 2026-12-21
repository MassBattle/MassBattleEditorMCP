/**
 * @mainpage MassBattleEditorMCP
 * @brief Author and inspect MassBattleFrame assets in a running Unreal Editor through MCP / 通过 MCP 在运行中的 Unreal 编辑器里制作和检查 MassBattleFrame 资产。
 * @details A MassBattle unit draws on animations, materials, renderer settings and gameplay configuration stored in separate Unreal assets. Building those pieces in the editor requires loading their references and generating connected outputs. MassBattleEditorMCP lets an automation client run those editor operations by asset path and inspect the resolved inputs, planned changes and results. It also provides tools to configure projectiles and adapt Niagara effects for batched playback. Niagara authoring requires Unreal Engine 5.8 or later. / 一个 MassBattle 单位要用到动画、材质、渲染设置和玩法配置，它们分散在多个 Unreal 资产里。制作时要在编辑器里加载这些引用，再生成彼此配套的成品。MassBattleEditorMCP 让自动化客户端按资产路径执行这些编辑操作，同时查看实际选中的输入、拟议改动和执行结果。它还提供投射物配置和 Niagara 批量播放适配工具。Niagara 制作要求 Unreal Engine 5.8 或更高版本。
 *
 * @ProductDocument
 * @par massbattle_ping
 * A client can list MCP tools while the Unreal editor bridge is unreachable. A separate round trip tells the client whether to diagnose connectivity before diagnosing the asset request. / MCP 可以列出工具，当前 Unreal 编辑器仍可能连不上。独立做一次往返，可以先排查连接，再排查资产请求。
 *
 * @par massbattle_ping usage / massbattle_ping 用法
 * Call without arguments. A request that reaches the editor bridge returns pong. / 无需传参。请求能到达编辑器桥接时返回 pong。
 *
 * @par niagara_batch_translate
 * Several effect adaptations repeat the same sequence of inspecting a source, copying it, applying graph edits and comparing the result. This batch entry coordinates those existing operations for each item, with per-item results and optional saving. / 批量适配特效时，每项都要读取来源、复制副本、编辑图和核对结果。这个入口逐项串起已有工具，集中返回每项结果，并按需保存。
 *
 * @par niagara_batch_translate usage / niagara_batch_translate 用法
 * Pass manifest.items with source_system_path, new_asset_name and package_path for each effect. Leave apply=false to check the intended batch. Set apply=true to copy, edit and compare the targets. / 给 manifest.items 的每项填写 source_system_path、new_asset_name 和 package_path。apply=false 检查计划，apply=true 复制、编辑并对照每个目标。
 *
 * @par Preview inputs and destination names / 预演批次的输入和去向
 * Leave apply=false to check the sources and resolved destinations before creating assets. In manifest.items provide between 1 and 256 entries. Each entry needs source_system_path, new_asset_name and package_path under /Game/. Set id to identify the item in the report. / 保持 apply=false，在创建资产前检查来源和计算出的目标位置。manifest.items 填 1 至 256 项。每项需要 source_system_path、new_asset_name 和位于 /Game/ 下的 package_path。可用 id 在报告里识别该项。
 *
 * @par Create and check each translated effect / 执行转换并逐项检查
 * Set apply=true to create the destination copies. Give each item edit.operations with the ordered operations described by niagara_apply_graph_edit, and comparison to configure niagara_compare_systems. An empty operations list checks the copied graph as it is. save_assets=true saves successful copies. Set manifest.stop_on_error=false to let independent items proceed after an item fails. / 设 apply=true 创建目标副本。每项的 edit.operations 按 niagara_apply_graph_edit 的操作填写，comparison 用于设置 niagara_compare_systems 的核对选项。operations 留空列表时检查副本原有的图。save_assets=true 保存成功的副本。设 manifest.stop_on_error=false 后，一项失败时独立的后续项可以继续。
 */

#pragma once

#include "CoreMinimal.h"
#include "Modules/ModuleManager.h"

DECLARE_LOG_CATEGORY_EXTERN(LogMassBattleEditorMCP, Log, All);

class FMassBattleEditorMCPModule : public IModuleInterface
{
public:
	virtual void StartupModule() override;
	virtual void ShutdownModule() override;
};
