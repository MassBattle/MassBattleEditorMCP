import asyncio
import json
import logging
import sys
from contextlib import asynccontextmanager
from typing import Any, AsyncIterator, Dict, Optional

from mcp.server.fastmcp import FastMCP

from mcp_config import COMMAND_TIMEOUT, CONNECT_TIMEOUT, UNREAL_HOST, UNREAL_PORT

try:
    if hasattr(sys.stdout, "reconfigure"):
        sys.stdout.reconfigure(line_buffering=True)
except Exception:
    pass

logging.basicConfig(
    level=logging.INFO,
    format="%(asctime)s - %(name)s - %(levelname)s - %(message)s",
    handlers=[logging.FileHandler("massbattle_mcp_server.log")],
)
logger = logging.getLogger("MassBattleMcpServer")


def _json_arg(value: Any, default: str = "{}") -> str:
    if value is None:
        return default
    if isinstance(value, str):
        return value if value.strip() else default
    return json.dumps(value, ensure_ascii=False)


def _json_arg_with_defaults(value: Any, defaults: Dict[str, Any]) -> str:
    if value is None:
        return json.dumps(defaults, ensure_ascii=False)
    if isinstance(value, dict):
        merged = dict(defaults)
        merged.update(value)
        return json.dumps(merged, ensure_ascii=False)
    if isinstance(value, str):
        if not value.strip():
            return json.dumps(defaults, ensure_ascii=False)
        try:
            parsed = json.loads(value)
        except Exception:
            return value
        if isinstance(parsed, dict):
            merged = dict(defaults)
            merged.update(parsed)
            return json.dumps(merged, ensure_ascii=False)
        return value
    return _json_arg(value)


class UnrealConnection:
    async def send_command(self, command: str, params: Optional[Dict[str, Any]] = None) -> Dict[str, Any]:
        try:
            reader, writer = await asyncio.wait_for(
                asyncio.open_connection(UNREAL_HOST, UNREAL_PORT),
                timeout=CONNECT_TIMEOUT,
            )
        except Exception as exc:
            return {
                "success": False,
                "error": f"Could not connect to MassBattleEditorMCP bridge at {UNREAL_HOST}:{UNREAL_PORT}: {exc}",
            }

        try:
            message = json.dumps({"command": command, "params": params or {}}, ensure_ascii=False)
            writer.write(message.encode("utf-8") + b"\0")
            await writer.drain()
            if writer.can_write_eof():
                writer.write_eof()

            chunks = []
            while True:
                chunk = await asyncio.wait_for(reader.read(4096), timeout=COMMAND_TIMEOUT)
                if not chunk:
                    break
                if b"\0" in chunk:
                    chunks.append(chunk[: chunk.find(b"\0")])
                    break
                chunks.append(chunk)

            payload = b"".join(chunks).decode("utf-8")
            if not payload:
                return {"success": False, "error": "Empty response from Unreal MassBattleEditorMCP bridge."}
            return json.loads(payload)
        except Exception as exc:
            logger.exception("MassBattle MCP command failed: %s", command)
            return {"success": False, "error": str(exc), "command": command}
        finally:
            writer.close()
            try:
                await writer.wait_closed()
            except Exception:
                pass


_unreal_connection: Optional[UnrealConnection] = None


def get_connection() -> UnrealConnection:
    global _unreal_connection
    if _unreal_connection is None:
        _unreal_connection = UnrealConnection()
    return _unreal_connection


@asynccontextmanager
async def server_lifespan(server: FastMCP) -> AsyncIterator[Dict[str, Any]]:
    get_connection()
    yield {}


mcp = FastMCP("MassBattleEditorMCP", lifespan=server_lifespan)


@mcp.tool()
async def massbattle_ping() -> Dict[str, Any]:
    """Test the Unreal Editor connection that asset calls depend on. Call without arguments. A reachable editor returns pong. / 排查资产调用前可以检查 Unreal 编辑器桥接，编辑器可达时返回 pong。"""
    return await get_connection().send_command("ping")


@mcp.tool()
async def unit_get_api_status() -> Dict[str, Any]:
    """Lists operations available in the unit API / 列出当前编辑器的单位工具能力。
    The registered MCP schema describes the Python entry points. This call reports the native unit API behind the current editor bridge, including its version. The tool names themselves are also discoverable through tools/list. / MCP 的工具签名来自 Python。这个入口能额外确认当前编辑器桥接后面的原生单位 API 版本。工具名本身可由 tools/list 取得。
    
    
    ### Usage / 用法
    Call without arguments to check the native unit API version and tool categories reported by the connected editor. / 无需传参，用于查看当前编辑器报告的原生单位 API 版本和操作类别。
    
    Returns: api_name, module and categorized tools. / 返回 api_name、module 和带分类的 tools。"""
    return await get_connection().send_command("MCP_UnitGetApiStatus")


@mcp.tool()
async def unit_list(options: Any = None) -> Dict[str, Any]:
    """Lists unit configurations in content folders / 列出内容目录下的单位配置。
    A batch edit needs to start with existing unit configurations. The scan can leave their values unloaded when all the caller needs is paths, or include balance values for a roster comparison. / 批量编辑先要圈定现有单位。只需要路径时可以省去加载数值，做全军数值对照时同一次扫描还能带出数值。
    
    
    ### Usage / 用法
    Use options.query to narrow asset paths. Set options.load_fields=true for a balance overview and pass a result path to unit_get for one unit's details. / 用 options.query 缩小对象路径范围。要快速看数值就开 options.load_fields，详细查看一个单位时把返回的路径交给 unit_get。
    
    options — Use query for a path fragment and load_fields to include balance fields. / MCP 的 options。query 按路径片段筛选，load_fields 决定是否读取数值字段。
    Returns: units, count, and total_scanned. / 返回单位列表 units、结果数 count 和扫描数 total_scanned。"""
    return await get_connection().send_command("MCP_UnitList", {"OptionsJson": _json_arg(options)})


@mcp.tool()
async def unit_get(unit_path: str, options: Any = None) -> Dict[str, Any]:
    """Reads a unit configuration or a Unit Source blueprint / 读取单位配置或单位源蓝图。
    A Source blueprint and its generated unit can diverge after a source edit. Read the source's export path and report when the question is which version the game can actually see. / 源蓝图改过以后，导出的单位可能还停在上一次制作结果。要查游戏读到哪一版，可以从源蓝图的导出去向和报告追到运行时配置。
    
    
    ### Usage / 用法
    Pass unit_path. Use options.detail to choose the amount of data or options.include_defaults to include fields with their default values. For a Source blueprint, inspect the export target and last export report. / 填写 unit_path。用 options.detail 选择读取深度，需查看默认值字段时开 options.include_defaults。源蓝图还可查看导出目标和最近的导出报告。
    
    unit_path — Object or package path of a unit asset or Source blueprint. / MCP 的 unit_path，填写单位资产或源蓝图的对象路径或包路径。
    options — Set detail to choose the amount of data and include_defaults to include default-valued fields. / MCP 的 options。用 detail 选择详略，用 include_defaults 返回默认值字段。
    Returns: Asset identity, Data, and detail level. A Source read also gives export_path, exported_unit, and last_report. / 返回资产身份、Data 与详略级别。源蓝图另有 export_path、exported_unit 和 last_report。"""
    return await get_connection().send_command(
        "MCP_UnitGet",
        {"UnitPath": unit_path, "OptionsJson": _json_arg(options)},
    )


@mcp.tool()
async def unit_get_schema(options: Any = None) -> Dict[str, Any]:
    """Reports the fields accepted by unit writes / 查询单位写入接受的字段。
    A caller cannot infer a reflected field name or nested type from the display label in the editor. The schema provides the contract needed to produce a patch that the unit writer can interpret. / 编辑器里的显示名推不出反射属性名和嵌套类型。构造写入补丁前，需要这份字段约定让单位写入器能识别它。
    
    
    ### Usage / 用法
    Set options.recursive=true to expand nested types and options.depth to bound the expansion. Use a returned field name when constructing unit_data for unit_write. / 设 options.recursive=true 展开嵌套类型，用 options.depth 控制展开层数。构造 unit_write 的 unit_data 时，使用返回的字段名。
    
    options — Set recursive to inspect nested fields. / MCP 的 options。用 recursive 展开子字段。
    Returns: The asset_class and fields array. / 返回 asset_class 和 fields 数组。"""
    return await get_connection().send_command("MCP_UnitGetSchema", {"OptionsJson": _json_arg(options)})


@mcp.tool()
async def unit_export(options: Any = None) -> Dict[str, Any]:
    """Writes unit balance data to a JSON or CSV file / 将单位数值导出为 JSON 或 CSV。
    Changing several units for balance needs a baseline that survives the editor session. This form reuses the unit scan and produces a file that can be compared against a later run. / 多单位调参需要一份离开编辑器也能保留的基线。这个入口复用单位扫描，留下可与后续导出比对的文件。
    
    
    ### Usage / 用法
    Use the same asset filters as unit_list. Set options.format=csv for a table or json for a structured snapshot. Give options.output_path when the comparison needs a particular file. / 沿用 unit_list 的资产筛选。options.format 设 csv 供表格使用，设 json 得到结构化快照。需要固定输出文件时指定 options.output_path。
    
    options — Supply scan filters, format as json or csv, and optionally output_path. / MCP 的 options，包含扫描条件、json 或 csv 格式，可指定 output_path。
    Returns: output_path, unit_count, format, and exported fields. / 返回 output_path、unit_count、format 和字段列表。"""
    return await get_connection().send_command("MCP_UnitExport", {"OptionsJson": _json_arg(options)})


@mcp.tool()
async def unit_write(unit_path: str, unit_data: Any, save_assets: bool = True) -> Dict[str, Any]:
    """Write the supplied fields directly to a unit or its source BP.
    Source edits synchronize changed fields to Mass. options.dry_run returns the diff without writing.
    Use unit_update_source for the BP Update button without field edits.
    """
    return await get_connection().send_command(
        "MCP_UnitMergeUpdate",
        {"UnitPath": unit_path, "UnitDataJson": _json_arg(unit_data), "bSaveAssets": save_assets},
    )


@mcp.tool()
async def unit_create(create_spec: Any, save_assets: bool = True) -> Dict[str, Any]:
    """Creates a unit asset or a Unit Source blueprint / 创建单位资产或单位源蓝图。
    A finished unit is what a level can reference. A Source blueprint is an input to future authoring. Both are created here, but their initial data and follow-up work differ. / 关卡要引用的是制成的单位，后续还要编辑和重复导出时则需要源蓝图。这个入口都能创建，二者需要的初始数据和后续步骤不同。
    
    
    ### Usage / 用法
    Give create_spec.unit_path, or asset_name and package_path. Use create_spec.template_unit to inherit a unit. Set asset_type=source_actor for a Source blueprint that will export a runtime unit later. / 指定 create_spec.unit_path，或同时给出 asset_name 和 package_path。template_unit 可继承已有单位。要制作日后可以导出的源蓝图时，选 asset_type=source_actor。
    
    create_spec — Choose asset_type=source_actor for a Source blueprint. Supply unit_path and use template_unit, unit_data, vat_data_asset and export_path where applicable. / MCP 的 create_spec。用 asset_type=source_actor 选择源蓝图，填写 unit_path，并按需指定 template_unit、unit_data、vat_data_asset 和 export_path。
    save_assets — Saves the new assets when true. / MCP 的 save_assets，为 true 时保存新资产。
    Returns: The created asset path and persistence result. / 返回新资产的路径和保存结果。
    
    ### Create a playable unit configuration / 创建运行时单位配置
    Supply create_spec.unit_path or both create_spec.asset_name and create_spec.package_path. Use template_unit to inherit a comparable unit's defaults, or omit it to use the project's default unit template. unit_data provides the new unit's overrides. / 指定 create_spec.unit_path，或同时填写 create_spec.asset_name 和 create_spec.package_path。template_unit 可继承同类单位的默认配置，省略时使用项目的默认单位模板。unit_data 填写新单位要覆盖的属性。
    
    ### Create an authoring blueprint / 创建单位源蓝图
    Set create_spec.asset_type=source_actor and supply the destination as above. template_unit can seed its unit fields. vat_data_asset can supply the data used to set up the skeletal driver, and export_path tells the blueprint where to export its finished unit. / 设 create_spec.asset_type=source_actor，并用上述方式指定创建路径。template_unit 为源蓝图提供起始配置，vat_data_asset 可为骨骼驱动组件提供数据，export_path 指定它以后导出单位成品的位置。"""
    return await get_connection().send_command(
        "MCP_UnitCreate",
        {"CreateSpecJson": _json_arg(create_spec), "bSaveAssets": save_assets},
    )


@mcp.tool()
async def unit_delete(unit_path: str, options: Any = None) -> Dict[str, Any]:
    """Previews or performs unit deletion / 预览或执行单位删除。
    Retiring a source can leave its generated unit and callers behind. The plan shows the referencers and whether the generated asset is included before choosing a move or permanent deletion. / 停用一个源蓝图时，它导出的单位和引用者可能仍在。先看计划是否包含成品及相关引用，再选回收还是永久删除。
    
    
    ### Usage / 用法
    Pass unit_path and leave options.dry_run=true to inspect referencers and the destination. Set dry_run=false and choose delete_mode=soft for recovery or hard for permanent removal. / 填写 unit_path，保留 options.dry_run=true 查看引用和去向。执行时设 dry_run=false，用 delete_mode=soft 移到回收目录，或用 hard 永久删除。
    
    unit_path — Select the unit asset or Source blueprint. / MCP 的 unit_path，指向单位资产或源蓝图。
    options — dry_run defaults to true. Select delete_mode and set trash_root or delete_exported_unit as needed. / MCP 的 options。dry_run 默认 true。用 delete_mode 选择删除方式，按需指定 trash_root 或 delete_exported_unit。
    Returns: A preview with would_delete, referencers, and applicability, or the deletion result. / 返回含 would_delete、引用及适用性的预览，或实际删除结果。
    
    ### Check what would be removed / 预览删除影响
    Use options.dry_run=true, the default. The plan shows referencers, whether the request can proceed, and the trash path for a soft delete. On a source blueprint, options.delete_exported_unit includes its generated configuration. / options.dry_run 默认为 true。预览返回引用者、是否可执行，以及软删除的回收路径。目标是源蓝图时，用 options.delete_exported_unit 把导出的单位也纳入计划。
    
    ### Remove from the original path and keep a recoverable copy / 移入回收目录
    Set options.dry_run=false and options.delete_mode=soft. The asset moves to a dated folder below options.trash_root, so it can be recovered if it is still needed. / 设 options.dry_run=false 和 options.delete_mode=soft。资产移入 options.trash_root 下按日期划分的目录，之后发现仍需要时可以找回。
    
    ### Permanently remove the asset / 永久删除
    Set options.dry_run=false and options.delete_mode=hard. The plan blocks referenced assets unless options.allow_referenced=true. Review the returned referencers before deciding whether to proceed. / 设 options.dry_run=false 和 options.delete_mode=hard。资产存在引用时，计划会阻止执行，除非显式设置 options.allow_referenced=true。先核对返回的引用者，再决定是否执行。"""
    return await get_connection().send_command(
        "MCP_UnitDelete",
        {"UnitPath": unit_path, "OptionsJson": _json_arg(options)},
    )


@mcp.tool()
async def unit_find_assets(query: Any) -> Dict[str, Any]:
    """Finds assets used to author units / 查找单位制作需要的资产。
    Authoring can begin with a mesh or bake before a MassBattle unit exists. A search limited to unit configurations would miss those inputs, so this endpoint searches the asset types used as sources. / 开工时可能只有网格或已有烘焙，单位配置还没创建。按单位列表找不到这些输入，因此这个入口按制作所需的资产类检索。
    
    
    ### Usage / 用法
    Set query.query to a name or path fragment and query.limit to cap the matches. Take the resulting mesh, blueprint, VAT or effect paths into the authoring calls. / 在 query.query 填名称或路径片段，query.limit 控制结果数。将返回的网格、蓝图、VAT 或特效路径交给制作工具。
    
    query — Use query for a path fragment and limit to cap the number of matches. / MCP 的 query 对象。query 匹配路径片段，limit 限制结果数。
    Returns: assets with object paths, classes and package folders, and count. / 返回 count 和 assets，其中每项包含对象路径、类型和包目录。"""
    return await get_connection().send_command("MCP_UnitFindAssets", {"QueryJson": _json_arg(query)})


@mcp.tool()
async def projectile_get_api_status() -> Dict[str, Any]:
    """Shows the projectile tools supported by the editor / 查询编辑器支持的投射物工具。
    This reads the projectile interface version and configuration type from the editor. The same client-side names are already listed by MCP tool discovery. / 这个调用从编辑器读取原生投射物接口版本和配置类型。公开工具名称也可以从 MCP 工具发现中取得。
    
    
    ### Usage / 用法
    Call without arguments to check the native projectile API version and supported asset type before constructing requests. / 无需传参。构造请求前，用它查看原生投射物 API 版本和支持的资产类。
    
    Returns: API version, supported asset type, write contract and tools. / 返回 API 版本、资产类型、写入约定和工具列表。"""
    return await get_connection().send_command("MCP_ProjectileGetApiStatus")


@mcp.tool()
async def projectile_list(options: Any = None) -> Dict[str, Any]:
    """Lists projectile configuration assets / 列出投射物配置资产。
    A single projectile config may be shared by several units. Search existing paths before cloning or tuning a shared config. / 一份投射物配置可以被多队单位共用。复制或调参前先检索已有路径，可以找到真正被共用的配置。
    
    
    ### Usage / 用法
    Use options.query to match path or name and options.limit to cap results. Set options.load_fields for a quick comparison across projectile assets. / 用 options.query 匹配名称或路径，options.limit 限制数量。打开 options.load_fields 可快速比较多份投射物的数值。
    
    options — Use query for path matching, limit for the result count, and load_fields for authored values. / MCP 的 options。query 匹配路径，limit 限制条数，load_fields 请求读取配置值。
    Returns: Asset summaries, searched roots, count, and total_scanned. / 返回资产摘要、搜索范围、count 和 total_scanned。"""
    return await get_connection().send_command(
        "MCP_ProjectileList",
        {"OptionsJson": _json_arg(options)},
    )


@mcp.tool()
async def projectile_query(query: Any = None) -> Dict[str, Any]:
    """Searches projectile configurations by asset path or name / 按资产路径或名称搜索投射物配置。
    The full argument is forwarded to projectile_list, so this is a second public name for the same scan and result. / 整个请求会转交给 projectile_list。两者是同一项检索的两个公开名称。
    
    
    ### Usage / 用法
    Pass query.query, query.limit or the same scan options used by projectile_list. Its result uses the projectile_list response fields. / 用 query.query、query.limit 或 projectile_list 接受的其他扫描项。返回字段与 projectile_list 相同。
    
    query — Use the projectile-list search text, roots, or result limit. / MCP 的 query，填写与列表操作相同的搜索文本、目录范围及数量限制。
    Returns: The matched asset summaries and scan counts. / 返回匹配资产摘要和扫描数量。"""
    return await get_connection().send_command(
        "MCP_ProjectileQuery",
        {"QueryJson": _json_arg(query)},
    )


@mcp.tool()
async def projectile_get(projectile_path: str, options: Any = None) -> Dict[str, Any]:
    """Reads one projectile configuration / 读取单个投射物配置。
    When a movement mode changes, settings for the previous mode can still be stored. Active view explains current behavior and full view exposes data that a mode switch may reactivate. / 切换移动模式后，旧模式的参数可能仍保存在资产里。生效视图用于看当前行为，完整视图用于核对哪些值可能在切换模式后重新生效。
    
    
    ### Usage / 用法
    Pass projectile_path and set options.view=active for effective fields or full for all stored values. Request validation or referencers when diagnosing an existing asset. / 填写 projectile_path。options.view=active 看生效字段，full 查看全部已存数值。排查资产时还可请求校验或引用者。
    
    projectile_path — Unreal object path of the projectile configuration asset. / MCP 的 projectile_path，填写投射物配置资产的 Unreal 对象路径。
    options — Select view or detail. Use include_inactive, include_validation, or include_referencers for additional data. / MCP 的 options。使用 view 或 detail 选择视图，并按需打开 include_inactive、include_validation 和 include_referencers。
    Returns: Configuration in data, selected view, movement and damage modes, and requested reports. / 返回 data 配置、视图、移动和伤害模式及所请求的报告。
    
    ### Active and full views / 当前生效字段和完整字段
    Read the active view to work on the configured movement and damage mode. Request view=full and include_validation=true when auditing inherited settings or diagnosing why a projectile behaves differently after switching modes. / 日常调参先读 active 视图，查看当前移动和伤害模式在用的字段。检查继承配置或排查模式切换后的差异时，使用 view=full 和 include_validation=true。"""
    return await get_connection().send_command(
        "MCP_ProjectileGet",
        {"ProjectilePath": projectile_path, "OptionsJson": _json_arg(options)},
    )


@mcp.tool()
async def projectile_get_schema(options: Any = None) -> Dict[str, Any]:
    """Describes projectile fields and patch rules / 查询投射物字段及补丁规则。
    A property can be meaningful only in certain movement or damage modes. The schema exposes those branches and array merge rules before a patch is constructed. / 某项属性可能只在特定移动或伤害模式下有用。写补丁前需要知道这些分支，以及列表更新会合并、追加还是替换。
    
    
    ### Usage / 用法
    Use options.depth to choose how far to expand reflected fields. Check the modes and array rules before building a projectile_write patch. / 用 options.depth 控制嵌套字段展开深度。构造 projectile_write 的补丁前，先核对模式和数组规则。
    
    options — Set depth to choose how far nested fields are expanded. / MCP 的 options。用 depth 控制嵌套字段的展开深度。
    Returns: Field definitions, mode conditions, and guidance on damage ownership and lifecycle triggers. / 返回字段定义、模式条件，以及伤害归属和生命周期触发约定。"""
    return await get_connection().send_command(
        "MCP_ProjectileGetSchema",
        {"OptionsJson": _json_arg(options)},
    )


@mcp.tool()
async def projectile_create(create_spec: Any, save_assets: bool = True) -> Dict[str, Any]:
    """Creates and validates a projectile configuration asset / 创建并校验投射物配置资产。
    A new configured projectile has to satisfy compatible movement, damage and trigger choices before units reference it. The tool builds a candidate from class defaults or a template and validates it before creating the asset. / 新投射物要先让移动、伤害和触发相互匹配，再交给单位引用。创建时先用默认或模板构造候选，校验后才生成资产。
    
    
    ### Usage / 用法
    Give create_spec.asset_name and package_path. Supply template_path if copying an existing config and check the returned validation before using the new asset. / 填写 create_spec.asset_name 和 package_path。要继承已有配置时加 template_path，使用新资产前看返回的校验结果。
    
    create_spec — Supply asset_name and an Unreal package_path such as /Game/Projectiles. Optionally provide template_path and initial data. / MCP 的 create_spec。指定 asset_name 及 /Game/Projectiles 这类 package_path，可按需提供 template_path 和初始数据。
    save_assets — Save modified assets when true. / MCP 的 save_assets，为 true 时保存修改后的资产。
    Returns: The asset and template paths, applied fields, resulting data and saved status. An occupied destination returns an error. / 返回资产和模板路径、已应用字段、结果配置及 saved。目标已有资产时返回错误。"""
    return await get_connection().send_command(
        "MCP_ProjectileCreate",
        {"CreateSpecJson": _json_arg(create_spec), "bSaveAssets": save_assets},
    )


@mcp.tool()
async def projectile_write(
    projectile_path: str,
    patch: Any,
    save_assets: bool = True,
) -> Dict[str, Any]:
    """Applies a partial update to a projectile asset / 局部更新投射物资产。
    Units already reference the target asset, so a bad partial edit would affect all of them. The patch is applied to a temporary copy and checked before updating the shared config. / 单位已经引用目标资产，局部改坏会影响所有引用者。因此先把补丁写入临时副本，通过检查后再写正式配置。
    
    
    ### Usage / 用法
    Pass projectile_path and the changed fields in patch. List entries merge by index by default. Use patch.options.append_arrays or array_mode=replace for intentional length or layout changes. / 填写 projectile_path，patch 指定要改的字段。列表默认按下标合并。确实要增加条目或重做整组时，使用 patch.options.append_arrays 或 array_mode=replace。
    
    projectile_path — Unreal object path of the projectile configuration asset. / MCP 的 projectile_path，填写投射物配置资产的 Unreal 对象路径。
    patch — Supply a nonempty object using Unreal property names. / MCP 的 patch，使用 Unreal 属性名填写非空对象。
    save_assets — Save modified assets when true. / MCP 的 save_assets，为 true 时保存修改后的资产。
    Returns: Changed field paths, resulting data, validation and saved status. / 返回变更字段路径、结果配置、校验报告和 saved 状态。
    
    ### Update particular entries / 按下标改现有条目
    Use the array property under patch and provide the entries to merge by index. Omitted fields on an existing entry retain their values. This is the default for tuning an existing trigger or effect. / 在 patch 里填写列表属性，按下标合并对应条目。已有条目中没填的字段沿用原值。这是调一条现有触发器或特效时的默认方式。
    
    ### Extend a trigger or effect list / 增加触发或特效条目
    Set patch.options.append_arrays=true when the patch needs to add entries beyond the current end. Existing indices still merge; appended entries must start at the next index. / 补丁需要在列表末尾增加条目时，设 patch.options.append_arrays=true。原有下标仍按合并规则更新，新条目从列表末尾的下一个下标开始。
    
    ### Replace a whole list / 替换整组配置
    Set patch.options.array_mode=replace and supply the full list that should remain. Provide an empty list when the desired result is to remove every entry. / 设 patch.options.array_mode=replace，并提供替换后应保留的完整列表。确实要清空全部条目时，可以传空列表。"""
    return await get_connection().send_command(
        "MCP_ProjectileWrite",
        {
            "ProjectilePath": projectile_path,
            "PatchJson": _json_arg(patch),
            "bSaveAssets": save_assets,
        },
    )


@mcp.tool()
async def projectile_validate(projectile_path: str, options: Any = None) -> Dict[str, Any]:
    """Checks whether a configured projectile is consistent / 校验投射物的配置是否一致。
    Write and create already preflight their candidates. This check is for a configuration that already exists, including one changed by other editor paths. / 写入和创建已经校验各自的候选。这个独立入口负责检查已经存在的配置，包括从编辑器其他入口改过的资产。
    
    
    ### Usage / 用法
    Pass projectile_path and inspect the configuration findings. Set options.include_referencers to see which callers might be affected by a fix. / 传入 projectile_path，查看配置校验发现。用 options.include_referencers 列出可能受修复影响的引用者。
    
    projectile_path — Unreal object path of the projectile configuration asset. / MCP 的 projectile_path，填写投射物配置资产的 Unreal 对象路径。
    options — Set include_referencers to list referencing assets. / MCP 的 options。用 include_referencers 获取引用此配置的资产。
    Returns: The validation report and optional referencers. / 返回 validation 和按需提供的引用资产。"""
    return await get_connection().send_command(
        "MCP_ProjectileValidate",
        {"ProjectilePath": projectile_path, "OptionsJson": _json_arg(options)},
    )


@mcp.tool()
async def projectile_delete(projectile_path: str, options: Any = None) -> Dict[str, Any]:
    """Previews or executes projectile removal / 预览或执行投射物资产移除。
    Removing a shared projectile path can strand all referencing units. Preview tells the caller which references need replacement and whether the selected removal is viable. / 移除一个共用投射物路径可能影响多份单位配置。预览用于找出要换掉的引用，并查看所选移除方式能否执行。
    
    
    ### Usage / 用法
    Pass projectile_path with options.dry_run=true to see referencers and the destination. Choose soft or hard in options.mode and set the required allow fields for the actual operation. / 填写 projectile_path，留 options.dry_run=true，先查引用者和去向。实际执行时用 options.mode 选 soft 或 hard，按该方式填写相应的允许字段。
    
    projectile_path — Unreal object path of the projectile configuration asset. / MCP 的 projectile_path，填写投射物配置资产的 Unreal 对象路径。
    options — dry_run defaults to true. mode selects the removal mode, and trash_root selects the trash folder. Override referenced, unsafe, or hard operations only with the corresponding explicit allow option. / MCP 的 options。dry_run 默认 true。mode 选择移除方式，trash_root 选择回收目录。含引用、非安全移动和硬删除各自需要显式的允许选项。
    Returns: Referencers, applicability and blocking reason. Execution reports the trash path or deleted count. / 返回引用、可执行性及阻挡原因。执行结果给出回收路径或实际删除数量。
    
    ### Check references and destination / 预览引用和去向
    Leave options.dry_run=true to inspect the referencers and whether the selected mode can proceed. In soft mode the report gives the destination below options.trash_root. / options.dry_run 保持 true，查看引用者和所选方式是否可执行。软删除预览还给出 options.trash_root 下的回收去向。
    
    ### Move into trash / 移入回收目录
    Set options.mode=soft and options.dry_run=false. Moving a loaded asset requires options.allow_unsafe_asset_move=true. The reference check also requires options.allow_referenced=true if there are referencers. / 设 options.mode=soft 和 options.dry_run=false。实际移动已加载的资产需要 options.allow_unsafe_asset_move=true。存在引用时还需 options.allow_referenced=true。
    
    ### Permanently delete / 永久删除
    Set options.mode=hard, options.dry_run=false and options.allow_hard_delete=true to request permanent removal. Referencers require replacement or an explicit options.allow_referenced override. / 设 options.mode=hard、options.dry_run=false 和 options.allow_hard_delete=true，要求永久删除。存在引用时需要先替换引用，或显式允许 options.allow_referenced。"""
    return await get_connection().send_command(
        "MCP_ProjectileDelete",
        {"ProjectilePath": projectile_path, "OptionsJson": _json_arg(options)},
    )


@mcp.tool()
async def style_summarize_units(options: Any = None) -> Dict[str, Any]:
    """Counts unit assets by style / 按风格统计单位资产。
    A folder cleanup can hide that the units actually disagree on style indices. The counts expose naming and index discrepancies before proposing moves. / 目录乱有时是因为单位本身的风格索引也不一致。先统计索引、家族和目录，可以识别有哪些分类问题要在移动前处理。
    
    
    ### Usage / 用法
    Use options to restrict the unit scan. Read the style indices, inferred style families and folder counts before choosing how to reorganize those units. / 用 options 限定扫描范围。调整目录前先查看风格索引、推断出的风格家族和各目录数量。
    
    options — Select the unit scan scope. / MCP 的 options，用单位扫描条件限定统计范围。
    Returns: Unit count and style or folder distributions. / 返回单位总数及风格与目录分布。"""
    return await get_connection().send_command("MCP_StyleSummarizeUnits", {"OptionsJson": _json_arg(options)})


@mcp.tool()
async def style_plan_organize_units(options: Any = None) -> Dict[str, Any]:
    """Previews unit moves based on style / 预览按单位风格整理资产的结果。
    A roster-wide style convention needs one proposed home for each unit. This planner groups by style. The editor's asset organization plan follows references from a particular unit. / 全单位库按风格摆放时，需要给每个单位算一个归属目录。这里依据是风格。编辑器的资产整理规划则从一个单位出发追它的引用。
    
    
    ### Usage / 用法
    Set options.target_root and the scan filters, then inspect the suggested destinations by unit. This preview prepares a layout review. / 在 options 中指定 target_root 和扫描范围，再逐个单位核对建议位置，用于审阅整体布局。
    
    options — Set target_root for the destination and select source assets through the scan filters. / MCP 的 options。target_root 指定目标根目录，扫描条件决定要整理的单位。
    Returns: moves with old and proposed object paths. / 返回 moves，每项有当前路径和建议目标路径。"""
    return await get_connection().send_command("MCP_StylePlanOrganizeUnits", {"OptionsJson": _json_arg(options)})


@mcp.tool()
async def editor_get_status() -> Dict[str, Any]:
    """Shows the MassBattle unit authoring capabilities available in the editor / 查看编辑器可用的 MassBattle 单位制作能力。
    Profile lookup, VAT baking and organization can be exposed by the same native editor module. This call reports that module's supported operations and version to clients that need to check the editor side. / 配方、VAT 制作和资产整理都由这个原生编辑器模块提供。调用方需要确认编辑器端能力时，这里读取它自报的操作和版本。
    
    
    ### Usage / 用法
    Call without arguments before choosing a VAT, Actor assembly, profile or asset move operation. Read the authoring capabilities reported by the editor. / 无需传参。选择 VAT、Actor 装配、预设或资产整理工具前，先看编辑器报告的制作能力。
    
    Returns: API identity and tools grouped by workflow. / 返回接口身份及按流程分组的工具。"""
    return await get_connection().send_command("MCP_EditorGetStatus")


@mcp.tool()
async def editor_list_profiles(options: Any = None) -> Dict[str, Any]:
    """Lists installed style profiles and authoring recipes / 列出已安装的风格与制作配方。
    Most units share import conventions. Listing installed profile IDs lets an editor select an existing convention before supplying per-unit overrides. / 同批单位往往共享制作约定。先取得已安装的预设 ID，就能选定一套规则，只提交这个单位特有的覆盖值。
    
    
    ### Usage / 用法
    Call with empty options to get available authoring recipes and style profile identifiers. Pass one identifier to editor_get_profile to inspect its defaults. / 直接调用可列出制作配方和风格预设 ID。将一个 ID 交给 editor_get_profile，查看实际默认值。
    
    options — An empty object lists the available profiles. / MCP 的 options。空对象列出可用配置。
    Returns: Style and recipe profiles with their IDs. / 返回风格配置、制作配方及其 ID。"""
    return await get_connection().send_command("MCP_EditorListProfiles", {"OptionsJson": _json_arg(options)})


@mcp.tool()
async def editor_get_profile(profile_type: str, profile_id: str) -> Dict[str, Any]:
    """Reads one style profile or recipe / 读取一项风格配置或配方。
    A profile ID alone does not show which settings an omitted field will inherit. The full profile is needed when reviewing a build that relies on those defaults. / 预设 ID 看不出省略某字段会采用什么值。审阅依赖默认值的制作计划时，需要读出这份预设的实际内容。
    
    
    ### Usage / 用法
    Set profile_type to style or recipe. Pass the profile_id from editor_list_profiles and review its defaults before using the profile in an edit. / profile_type 选 style 或 recipe，profile_id 取自 editor_list_profiles。用返回结果核对编辑操作将采纳的默认值。
    
    profile_type — Use style or recipe. / MCP 的 profile_type，取 style 或 recipe。
    profile_id — Identifier from editor_list_profiles. / MCP 的 profile_id，来自 editor_list_profiles。
    Returns: Profile contents and source file. Invalid or missing profiles return an error. / 返回配置内容和来源文件。配置无效或缺失时返回错误。"""
    return await get_connection().send_command(
        "MCP_EditorGetProfile",
        {"ProfileType": profile_type, "ProfileId": profile_id},
    )


@mcp.tool()
async def editor_plan_create_vat_unit(spec: Any) -> Dict[str, Any]:
    """Previews the assets and paths needed to build a VAT unit / 预览制作 VAT 单位所需资产及输出路径。
    One bake writes a mesh, textures and playback configuration. Resolve the chosen inputs and paths up front so the caller can see when an omitted option points the outputs somewhere unexpected. / 一次烘焙会生成网格、纹理和播放配置。先算清实际输入和输出路径，才能发现某个省略项是否把成品导向了意料之外的位置。
    
    
    ### Usage / 用法
    Give spec.skeletal_mesh, unit_name and target_package_path with the intended settings. Inspect the resolved input and destination assets before validating or building. / 用 spec.skeletal_mesh、unit_name 和 target_package_path 指定网格和目标，连同预期配置一起提交。执行或校验前先看解析出的输入、产物和路径。
    
    spec — Supply skeletal_mesh, unit_name and target_package_path. Use target_unit for an existing unit or template_unit and target_unit_package_path for a new one. / MCP 的 spec。填写 skeletal_mesh、unit_name 和 target_package_path。已有单位用 target_unit，新单位用 template_unit 和 target_unit_package_path。
    Returns: Resolved input and output paths, execution steps, and applicable or unresolved findings. / 返回解析后的输入输出路径、步骤以及适用性和待解决问题。"""
    return await get_connection().send_command("MCP_EditorPlanCreateVatUnit", {"SpecJson": _json_arg(spec)})


@mcp.tool()
async def editor_validate_create_vat_unit(spec: Any) -> Dict[str, Any]:
    """Checks whether a VAT specification is ready to build / 检查 VAT 制作规格是否可执行。
    A resolved path can still refer to a missing or incompatible asset. The build runs preflight automatically, and this separate call lets the caller check the same prerequisites without starting the bake. / 路径算出来了，仍可能指向缺失或不匹配的资产。制作流程会自动预检，单独的校验入口适用于还不准备开始烘焙的时候。
    
    
    ### Usage / 用法
    Send the same spec you intend to build. Use the findings to correct the mesh, animations, material and output paths before calling editor_apply_create_vat_unit. / 传入准备实际制作的 spec。根据校验报告补齐网格、动画、材质和输出路径，再调用 editor_apply_create_vat_unit。
    
    spec — Use the VAT creation fields accepted by editor_apply_create_vat_unit. / MCP 的 spec，使用 editor_apply_create_vat_unit 接受的制作字段。
    Returns: valid, issues and execution_preview. / 返回 valid、issues 和 execution_preview。"""
    return await get_connection().send_command("MCP_EditorValidateCreateVatUnit", {"SpecJson": _json_arg(spec)})


@mcp.tool()
async def editor_apply_create_vat_unit(
    spec: Any,
    save_assets: bool = True,
    compact_response: bool = True,
) -> Dict[str, Any]:
    """Builds a MassBattle unit that plays VAT animation on a static mesh / 制作通过静态网格播放 VAT 动画的 MassBattle 单位。
    Playback fails when the generated mesh, texture sampling and unit animation slots disagree. The build produces those dependent outputs together from the resolved VAT specification. / 网格、纹理采样和单位动画槽互相对不上，成品就播不了。这个入口用同一份规格生成这些相互依赖的产物。
    
    
    ### Usage / 用法
    Pass the skeletal mesh, destination, playback material and nonempty spec.animations, plus the renderer and bake settings described on the tool page. Choose dry_run for a preview and save_assets for disk output. / 给出骨骼网格、生成位置、播放材质、至少一项 spec.animations，以及详情中的渲染器和烘焙设置。用 dry_run 预览，用 save_assets 控制保存。
    
    spec — Set skeletal_mesh, unit_name, target_package_path, parent_material, source_renderer_class, niagara_system, vat_sample_rate and animations. Use dry_run for a preview or overwrite_existing to allow output replacement. / MCP 的 spec。设置 skeletal_mesh、unit_name、target_package_path、parent_material、source_renderer_class、niagara_system、vat_sample_rate 和 animations。dry_run 预览，overwrite_existing 允许替换输出。
    save_assets — Save the changed assets when true. / MCP 的 save_assets，为 true 时保存被修改的资产。
    Returns: Plan and validation in preview mode. Execution returns the output summary and recorded steps. The MCP compact_response argument controls the response size. / 预览返回计划和校验。执行返回生成摘要和步骤，MCP 的 compact_response 控制结果详略。
    
    ### Choosing the input / 如何选择来源
    Use this tool for a prepared Skeletal Mesh with the animation sequences you want to bake. If the final appearance is assembled from components or includes a socket-mounted weapon, plan and apply the Actor workflow so it assembles the source mesh first. Use an animation-only audit to inspect a previous bake without creating another unit. / 来源已经是一份骨骼网格且动作已选好时，用本工具。如果最终外观由多个组件组成，或武器通过挂点装配，走 Actor 制作流程，让它先合成来源网格。检查现有烘焙时可用动画审计接口。
    
    ### Check the actual build specification / 预演制作
    Set spec.dry_run=true and provide the inputs for the intended build. The response resolves the specification and reports validation and planned output paths. This lets the caller correct an asset selection before starting the bake. / 给出实际准备使用的输入，并设 spec.dry_run=true。结果会解析规格、返回校验结果和预计输出路径，方便在开始烘焙前纠正选错的资产。
    
    ### Build the mesh, textures and runtime unit / 烘焙并生成单位
    Set spec.dry_run=false to generate the assets after preflight. Use spec.target_unit to update an existing unit's VAT setup. For a new unit, use spec.template_unit, spec.target_unit_package_path and spec.subtype to specify its starting settings and destination. spec.overwrite_existing=true allows replacing generated assets at an existing path. save_assets controls whether the result is written to disk. / 设 spec.dry_run=false，通过预检后生成资产。用 spec.target_unit 更新已有单位的 VAT 设置。创建新单位时，用 spec.template_unit、spec.target_unit_package_path 和 spec.subtype 指定起始设置与成品位置。spec.overwrite_existing=true 允许替换已有路径上的生成资产。save_assets 决定是否将结果写入磁盘。
    
    compact_response
    Defaults to true for a shorter result in MCP. Use false to see the full execution report when investigating a build. An explicit compact_response in spec takes precedence. / MCP 默认为 true，返回精简结果。排查制作步骤时传 false 可看完整执行报告。若 spec 中已显式设置 compact_response，以其中的值为准。"""
    return await get_connection().send_command(
        "MCP_EditorApplyCreateVatUnit",
        {"SpecJson": _json_arg_with_defaults(spec, {"compact_response": compact_response}), "bSaveAssets": save_assets},
    )


@mcp.tool()
async def unit_update_source(source_path: str, save_assets: bool = True) -> Dict[str, Any]:
    """Run the source blueprint's Export / Update action."""
    return await get_connection().send_command(
        "MCP_UnitUpdateSource", {"SourcePath": source_path, "bSaveAssets": save_assets}
    )


@mcp.tool()
async def editor_plan_create_vat_unit_from_selection(options: Any = None) -> Dict[str, Any]:
    """Previews a VAT build from selected editor assets / 预览从编辑器选区制作 VAT。
    The selected assets can include several meshes or animations, and the inferred spec may map them differently from what the caller expects. This entry exposes the resolved selection before passing it to the standard planner. / 选区里可能有多个网格和动画，自动匹配的结果未必符合预期。这个入口先展示解析结果，再用同一套 VAT 规划器计算产物。
    
    
    ### Usage / 用法
    Use the current Content Browser selection or give asset paths in options.selected_assets. Check the mesh, animation assignments and predicted output paths. / 用内容浏览器当前选区，或给 options.selected_assets 填对象路径。查看工具选出的网格、分配的动画和预计生成位置。
    
    options — Set selected_assets to supply an explicit list in place of the editor selection. Additional options complete the VAT specification. / MCP 的 options。用 selected_assets 给出明确选区，其他字段补全 VAT 规格。
    Returns: The selection, resolved_spec, plan and ready_to_apply flag. / 返回选区、resolved_spec、计划和 ready_to_apply。
    
    ### Use the editor's current selection / 使用编辑器当前选区
    Select a skeletal mesh and its animation assets in the Content Browser, then omit options.selected_assets. The plan reports the resolved sources and output paths. / 在内容浏览器里选中骨骼网格和对应动画，调用时省略 options.selected_assets。计划会列出实际解析出的来源和输出路径。
    
    ### Supply a selection by path / 使用调用方给出的资产选区
    Set options.selected_assets to the object paths of the chosen assets. In an automated batch this keeps the plan independent of whichever assets happen to be selected in the editor. / 在 options.selected_assets 填入选中资产的对象路径。自动批处理可以用确定的资产准备计划，避免受编辑器当时选中了什么影响。"""
    return await get_connection().send_command(
        "MCP_EditorPlanCreateVatUnitFromSelection",
        {"OptionsJson": _json_arg(options)},
    )


@mcp.tool()
async def editor_apply_create_vat_unit_from_selection(
    options: Any = None,
    save_assets: bool = True,
    compact_response: bool = True,
) -> Dict[str, Any]:
    """Builds a VAT unit using the resolved editor selection / 用解析后的编辑器选区制作 VAT 单位。
    This takes the editor or explicit selection as input, resolves a spec and calls the standard build. Its separate value is the selection adapter. / 这是标准制作用于处理选区的入口。额外承担的是把编辑器或显式选区转换成制作规格。
    
    
    ### Usage / 用法
    Keep the reviewed editor selection or pass options.selected_assets explicitly. Supply the remaining build options and call with save_assets for the output. / 保留已审阅的选区，或显式填写 options.selected_assets。补齐制作选项，再用 save_assets 控制保存。
    
    options — selected_assets supplies an explicit asset list. Other options control VAT creation. / MCP 的 options。selected_assets 可提供明确的资产清单，其他字段用于控制 VAT 制作。
    save_assets — Save the changed assets when true. / MCP 的 save_assets，为 true 时保存被修改的资产。
    Returns: The resolved selection and spec, with apply_result or apply_summary. MCP compact_response controls the level of detail. / 返回解析出的选区和规格，以及 apply_result 或 apply_summary。MCP 的 compact_response 控制详略。
    
    ### Build from the editor's current selection / 制作当前选区里的单位
    Omit options.selected_assets to use assets currently selected in the Content Browser. Use this after reviewing the selection plan in the same editor state. / 省略 options.selected_assets，使用内容浏览器当前选中的资产。保持选区不变并审阅通过后，可以直接制作。
    
    ### Build from an explicit selection / 制作指定的一组资产
    Supply options.selected_assets with asset paths when the selection comes from another tool or a batch. Use options.dry_run to review the resolved plan and the chosen output before baking. / 选区来自另一个工具或一批待制作资产时，把对象路径填入 options.selected_assets。可以用 options.dry_run 在烘焙前核对解析结果和成品路径。
    
    compact_response
    Defaults to true for a shorter result in MCP. Use false to see the full execution report when investigating a build. An explicit compact_response in options takes precedence. / MCP 默认为 true，返回精简结果。排查制作步骤时传 false 可看完整执行报告。若 options 中已显式设置 compact_response，以其中的值为准。"""
    return await get_connection().send_command(
        "MCP_EditorApplyCreateVatUnitFromSelection",
        {"OptionsJson": _json_arg_with_defaults(options, {"compact_response": compact_response}), "bSaveAssets": save_assets},
    )


@mcp.tool()
async def editor_inspect_actor_assembly(actor_path: str, options: Any = None) -> Dict[str, Any]:
    """Inspects how an Actor can be assembled for VAT / 检查 Actor 能否装配为 VAT 来源。
    The visible Actor can be assembled from separate body, equipment and material overrides. Reading the resolved assembly reveals which pieces and bind bones the bake would actually use. / Actor 的外观可能是身体、武器和覆盖材质拼出来的。先读实际装配结果，能查到烘焙会选哪些部件、绑定哪些骨骼。
    
    
    ### Usage / 用法
    Pass actor_path. Use options.component_overrides when selecting components or supplying overrides. Check the resolved materials, weapon binding and bounds before baking. / 填写 actor_path。要选择组件或覆写其配置时用 options.component_overrides。烘焙前核对实际材质、武器挂点和范围。
    
    actor_path — Actor Blueprint or class object path. / MCP 的 actor_path，填写 Actor 蓝图或类路径。
    options — Use component_overrides to select included components or their authoring overrides. / MCP 的 options。用 component_overrides 选择参与装配的组件或覆盖设置。
    Returns: Component and binding reports, bounds, issues and can_assemble. / 返回组件和绑定报告、包围盒、问题及 can_assemble。"""
    return await get_connection().send_command(
        "MCP_EditorInspectActorAssembly",
        {"ActorPath": actor_path, "OptionsJson": _json_arg(options)},
    )


@mcp.tool()
async def editor_inspect_vat_animation(spec: Any) -> Dict[str, Any]:
    """Audits an existing VAT bake against its mesh and animations / 检查已有 VAT 烘焙与网格及动画的对应关系。
    A static-looking baked unit can come from missing frame motion, bad skin weights or a playback sampling mismatch. Measuring those separately narrows the diagnosis. / 烘焙资产齐全仍可能不动，原因可能是帧数据没变化、权重有问题，或播放采样错位。把这些项各自测出，便于定位哪一段不一致。
    
    
    ### Usage / 用法
    Pass spec.vat_data_asset and, when comparing against a particular mesh, supply skeletal_mesh or static_mesh. Inspect the motion, weights and playback lookup report. / 用 spec.vat_data_asset 指定烘焙数据。要与某个网格核对时，再填 skeletal_mesh 或 static_mesh。查看动作变化、权重和播放采样结果。
    
    spec — Supply vat_data_asset or anim_to_texture_data_asset. Optional skeletal_mesh, static_mesh and ground_tolerance_uu (Unreal units) narrow the audit. / MCP 的 spec。填写 vat_data_asset 或 anim_to_texture_data_asset，可用 skeletal_mesh、static_mesh 及以 Unreal 单位表示的 ground_tolerance_uu 指定检查范围。
    Returns: Evidence for UVs, weights, animation motion and materials, plus detected issues. / 返回 UV、权重、动画运动和材质的检查结果及问题。"""
    return await get_connection().send_command(
        "MCP_EditorInspectVatAnimation",
        {"SpecJson": _json_arg(spec)},
    )


@mcp.tool()
async def editor_plan_create_vat_unit_from_actor(spec: Any) -> Dict[str, Any]:
    """Previews VAT creation from an Actor Blueprint / 预览从 Actor 蓝图制作 VAT 单位。
    Actor baking has an extra assembly output before normal VAT outputs. Previewing both stages shows which body and weapon lead to which intermediate mesh and final unit. / Actor 烘焙比普通网格多一步装配。预览把身体和武器、中间网格、最终单位的路径连起来，便于核对选择。
    
    
    ### Usage / 用法
    Set spec.actor_class, output name and destination, with component_overrides for the intended assembly. Check the selected pieces and downstream bake layout before building. / 在 spec 中指定 actor_class、名称和目标位置，需要指定装配方式时再给 component_overrides。开始制作前核对装了哪些部件、烘焙会生成到哪里。
    
    spec — Set actor_class, output folder/name, and optional component_overrides and VAT settings. / MCP 的 spec。设置 actor_class 和输出目录或名称，按需填写 component_overrides 及 VAT 配置。
    Returns: The proposed assembled mesh, resolved_vat_spec, applicability and issues. / 返回计划装配网格、resolved_vat_spec、适用性和问题。"""
    return await get_connection().send_command(
        "MCP_EditorPlanCreateVatUnitFromActor",
        {"SpecJson": _json_arg(spec)},
    )


@mcp.tool()
async def editor_apply_create_vat_unit_from_actor(
    spec: Any,
    save_assets: bool = True,
    compact_response: bool = True,
) -> Dict[str, Any]:
    """Assembles an Actor and builds its VAT unit / 装配 Actor 并制作对应的 VAT 单位。
    A VAT bake consumes one skeletal mesh. The Actor input can contain several components, so this form first assembles the mesh and then hands it to the standard VAT build. / VAT 烘焙读的是一份骨骼网格。Actor 可能包含多个部件，因此这个入口先组装网格，再交给标准烘焙。
    
    
    ### Usage / 用法
    Set spec.actor_class and the VAT settings. Use dry_run to review the assembly, or execute to create the intermediate skeletal mesh and bake its VAT unit. / 填写 spec.actor_class 和 VAT 设置。用 dry_run 预演装配，确认后执行，生成中间骨骼网格并烘焙成 VAT 单位。
    
    spec — Supply actor_class and VAT settings. Use assembled_skeletal_mesh_path to set the assembly destination, overwrite_existing to allow replacement, or dry_run for a preview. / MCP 的 spec。填写 actor_class 和 VAT 设置。assembled_skeletal_mesh_path 指定装配输出，overwrite_existing 允许替换，dry_run 用于预览。
    save_assets — Save the changed assets when true. / MCP 的 save_assets，为 true 时保存被修改的资产。
    Returns: The plan or the assembled mesh, resolved VAT specification and vat_result. / 返回计划，或装配网格、解析后的 VAT 规格和 vat_result。
    
    ### Preview the assembly and planned bake / 预演 Actor 装配和烘焙
    Supply spec.actor_class and set spec.dry_run=true. Use the resolved assembly and bake plan to check the body, weapon and destination before generating assets. / 填写 spec.actor_class 并设 spec.dry_run=true。先用返回的装配信息和烘焙计划核对身体、武器和成品路径，再决定是否生成资产。
    
    ### Generate VAT from the assembled Actor / 从装配后的 Actor 生成 VAT
    Set spec.dry_run=false to assemble and bake from the selected components. Set spec.assembled_skeletal_mesh_path when the intermediate mesh needs a particular destination. Use save_assets to retain the generated assets. / 设 spec.dry_run=false，把选定组件装配成骨骼网格并开始烘焙。中间网格需要指定位置时填写 spec.assembled_skeletal_mesh_path，使用 save_assets 控制是否保存产物。
    
    compact_response
    Defaults to true for a shorter result in MCP. Use false to see the full execution report when investigating a build. An explicit compact_response in spec takes precedence. / MCP 默认为 true，返回精简结果。排查制作步骤时传 false 可看完整执行报告。若 spec 中已显式设置 compact_response，以其中的值为准。"""
    return await get_connection().send_command(
        "MCP_EditorApplyCreateVatUnitFromActor",
        {"SpecJson": _json_arg_with_defaults(spec, {"compact_response": compact_response}), "bSaveAssets": save_assets},
    )


@mcp.tool()
async def editor_plan_organize_unit_assets(unit_path: str, options: Any = None) -> Dict[str, Any]:
    """Previews how to organize a unit and its related assets / 预览如何整理单位及其关联资产。
    An asset adjacent to a unit may be shared by many other units. Following references and using managed roots lets the plan show which files would move with this unit before moving anything. / 单位旁边的文件也可能是别人共用的资产。用引用和受管目录算出移动范围，可以先核对有哪些依赖会跟着这一个单位走。
    
    
    ### Usage / 用法
    Pass unit_path and select the layout with options.style_profile and target_root or target_package_path. Inspect proposed moves and conflicts, optionally limiting which roots participate with managed_roots. / 填写 unit_path，用 options.style_profile 和 target_root 或 target_package_path 选布局。查看拟移动资产和冲突，必要时用 managed_roots 限定参与范围。
    
    unit_path — Existing unit or supported Unit Source blueprint. / MCP 的 unit_path，填写已有单位或受支持的单位源蓝图。
    options — Use style_profile and target_root or target_package_path to select the layout. managed_roots limits participating folders. / MCP 的 options。用 style_profile 和 target_root 或 target_package_path 选择布局，managed_roots 限定参与目录。
    Returns: The resolved layout and per-asset source, destination and checks. / 返回解析后的布局以及每项资产的来源、目标和检查结果。"""
    return await get_connection().send_command(
        "MCP_EditorPlanOrganizeUnitAssets",
        {"UnitPath": unit_path, "OptionsJson": _json_arg(options)},
    )


@mcp.tool()
async def editor_apply_organize_unit_assets(
    unit_path: str,
    options: Any = None,
    save_assets: bool = True,
) -> Dict[str, Any]:
    """Previews or performs the unit asset moves / 预览或执行单位资产移动。
    The apply entry calls the same planner and exposes its output when dry_run is true. Its distinct job is running the reviewed AssetTools moves when dry_run is false. / 这个入口调用同一个规划器，dry_run=true 可直接看到规划结果。它独有的职责是在 dry_run=false 时执行符合条件的资产移动。
    
    
    ### Usage / 用法
    Pass unit_path and the planner's layout options. Keep options.dry_run=true to review the move list, or set it false to perform the eligible moves. / 填写 unit_path 和规划工具的布局选项。options.dry_run 保持 true 可以审阅移动表，设 false 才实际移动符合条件的资产。
    
    unit_path — Existing unit or supported Unit Source blueprint. / MCP 的 unit_path，填写已有单位或受支持的单位源蓝图。
    options — Use the planner's layout fields. dry_run defaults to true. / MCP 的 options，接受计划接口的布局字段。dry_run 默认 true。
    save_assets — Save the changed assets when true. / MCP 的 save_assets，为 true 时保存被修改的资产。
    Returns: The preview plan or executed steps with the actual moved count and failures. / 返回预览计划，或执行步骤、实际移动条数及失败信息。
    
    ### Review the proposed moves / 核对移动表
    Leave options.dry_run=true to see the planned paths, skipped assets and blocked moves. The preview lets the caller see which dependencies will be relocated together with the unit. / options.dry_run 保持 true，查看规划的路径、跳过的资产和受阻的移动项。这样能在执行前核对哪些依赖会跟随单位一起搬迁。
    
    ### Move the selected assets / 执行移动
    Set options.dry_run=false to move eligible assets. A blocked plan is reported before the move loop begins. The result shows which individual moves completed. / 设 options.dry_run=false，执行符合条件的资产移动。计划受阻会在开始移动前报告，执行结果会逐项列出完成情况。"""
    return await get_connection().send_command(
        "MCP_EditorApplyOrganizeUnitAssets",
        {"UnitPath": unit_path, "OptionsJson": _json_arg(options), "bSaveAssets": save_assets},
    )


@mcp.tool()
async def effect_asset_get_api_status() -> Dict[str, Any]:
    """Lists the visual effect asset tools / 列出特效资产工具。
    This is the editor-side capability report for asset and renderer commands. The published tool names are already in tools/list, and this call reports the native implementation behind the bridge. / 这个入口报告编辑器端支持的资产和渲染器命令。公开名称已经在 tools/list 里，独立调用读取的是桥接后的原生实现状态。
    
    
    ### Usage / 用法
    Call without arguments to see available asset inspection, cloning and renderer configuration operations. / 无需传参，用它查看当前编辑器提供的资产检查、复制和渲染器配置操作。
    
    Returns: The API's identity and supported tools. / 返回接口身份和可用工具列表。"""
    return await get_connection().send_command("MCP_EffectAssetGetApiStatus")


@mcp.tool()
async def effect_asset_query(query: Any) -> Dict[str, Any]:
    """Finds supported effect assets in a content folder / 在内容目录中查找受支持的特效资产。
    Converting a source effect can require a system, materials and textures before any of them are loaded. Class filtering locates that mixed set in one asset lookup. / 开始转换时，需要一起找系统、材质或纹理，且尚未加载它们。按类筛选使同一次资产检索可以覆盖这组输入。
    
    
    ### Usage / 用法
    Use query.root and query.query to narrow the search. Give class paths in query.classes when looking for a particular type, and set recursive_classes to include derived classes. / 用 query.root 和 query.query 缩小目录和名称范围。只找某类资产时填 query.classes，需包含派生类时开 recursive_classes。
    
    query — Supply query, root or path, limit, and optional class paths in classes. recursive_classes includes subclasses. / MCP 的 query。可填 query、root 或 path、limit 及 classes 中的类路径。recursive_classes 控制是否匹配子类。
    Returns: Asset matches, count, and the effective query and root. / 返回匹配资产、条数及实际使用的查询与根目录。"""
    return await get_connection().send_command("MCP_EffectAssetQuery", {"QueryJson": _json_arg(query)})


@mcp.tool()
async def effect_asset_read_summary(asset_path: str, options: Any = None) -> Dict[str, Any]:
    """Inspects a visual effect asset using its actual type / 按实际类型读取特效资产摘要。
    A dependency path alone cannot explain how a source effect uses an asset. A class-specific summary exposes the settings that matter for preserving its visual behavior. / 只有依赖路径看不出原特效怎么使用这个资产。按类读摘要能查到适配时要保留的显示设置。
    
    
    ### Usage / 用法
    Pass an asset_path from effect_asset_query. Read the class-specific sections to inspect the dependencies and effect settings of that asset. / 传入 effect_asset_query 找到的 asset_path。查看该资产类型对应的摘要，以了解实际依赖和特效配置。
    
    asset_path — Unreal object path of the effect asset. / MCP 的 asset_path，填写特效资产的 Unreal 对象路径。
    options — Pass an empty object for the default summary. / MCP 的 options。空对象使用默认摘要。
    Returns: Asset identity and type-specific inspection fields. / 返回资产身份和与类型对应的检查字段。"""
    return await get_connection().send_command(
        "MCP_EffectAssetReadSummary",
        {"AssetPath": asset_path, "OptionsJson": _json_arg(options)},
    )


@mcp.tool()
async def effect_asset_export_text(asset_path: str, options: Any = None) -> Dict[str, Any]:
    """Exports an effect asset summary as comparable text / 将特效资产摘要导出为可对比的文本。
    A review across editor sessions needs a stable artifact to compare. The text snapshot retains asset settings and dependencies without requiring both sessions to be open. / 审阅跨了多个编辑会话时，需要稳定的对照物。文本快照留下资产设置和依赖，两个会话不用同时打开。
    
    
    ### Usage / 用法
    Pass asset_path and use options.write_file to control whether to write the returned text to disk. Capture the same asset before and after a conversion for comparison. / 传入 asset_path，用 options.write_file 控制是否写文件。对同一资产在转换前后各导出一次，可以比对结果。
    
    asset_path — Unreal object path of the effect asset. / MCP 的 asset_path，填写特效资产的 Unreal 对象路径。
    options — Set write_file to save the text as a file. / MCP 的 options。用 write_file 将文本保存成文件。
    Returns: The summary and text, plus text_path when a file is written. / 返回摘要和文本。写入文件时另给出 text_path。"""
    return await get_connection().send_command(
        "MCP_EffectAssetExportText",
        {"AssetPath": asset_path, "OptionsJson": _json_arg(options)},
    )


@mcp.tool()
async def effect_asset_soft_delete(asset_path: str, options: Any = None) -> Dict[str, Any]:
    """Previews or moves an effect asset into trash / 预览或将特效资产移入回收目录。
    Effects can share a resource that an author assumes is obsolete. Listing referencers before moving it gives the author a chance to replace those references. / 多个特效可能共用一个看似已经不用的资源。回收前列出引用者，便于先把还在用的引用换掉。
    
    
    ### Usage / 用法
    Pass asset_path and use options.dry_run=true to view referencers and the trash destination. When ready to move, set dry_run=false with the applicable allow options. / 传入 asset_path，设 options.dry_run=true 查看引用者和回收位置。执行移动时设 dry_run=false，并填写适用的允许选项。
    
    asset_path — Unreal object path of the effect asset. / MCP 的 asset_path，填写特效资产的 Unreal 对象路径。
    options — Use dry_run or preview_only for a preview and trash_root or trash_package_path for the destination. Referenced and unsafe moves require the corresponding overrides. / MCP 的 options。dry_run 或 preview_only 用于预览，trash_root 或 trash_package_path 选择目标。含引用或非安全移动需要对应的授权选项。
    Returns: applicable, blocked_reason, trash_path and moved. / 返回 applicable、blocked_reason、trash_path 和 moved。
    
    ### See whether the asset can be retired / 预览能否回收
    Leave options.dry_run=true. The response shows hard and soft referencers and the planned trash location. Use options.trash_root or options.trash_package_path when the asset should be moved to a particular recovery area. / options.dry_run 保持 true，查看硬引用、软引用和预计的回收位置。资产需要移到指定回收位置时，可用 options.trash_root 或 options.trash_package_path。
    
    ### Retire the asset while retaining it for recovery / 执行可恢复的回收
    Set options.dry_run=false to execute the move. The call requires options.allow_unsafe_asset_move to authorise the move in the active editor. If the asset has referencers, replace them first or explicitly set options.allow_referenced=true. / 设 options.dry_run=false 执行移动。当前编辑器里实际移动需要用 options.allow_unsafe_asset_move 授权。如有引用，先替换引用，或显式设 options.allow_referenced=true。"""
    return await get_connection().send_command(
        "MCP_EffectAssetSoftDelete",
        {"AssetPath": asset_path, "OptionsJson": _json_arg(options)},
    )


@mcp.tool()
async def effect_duplicate_asset(source_asset_path: str, new_asset_name: str, package_path: str, save_assets: bool = True) -> Dict[str, Any]:
    """Copies an effect asset into a specified folder / 将特效资产复制到指定目录。
    The original is needed as a reference while editing a variant. Making an unsaved copy creates a working asset that can be compared and discarded in the same session. / 做变体时还要保留原件作比较基准。创建未保存副本可以在同一会话里编辑、比对，失败时丢弃。
    
    
    ### Usage / 用法
    Give source_asset_path, new_asset_name and package_path. Set save_assets=false to leave a disposable copy for editing and comparison. / 填写 source_asset_path、new_asset_name 和 package_path。设 save_assets=false，可以留下用于编辑和比对、失败时可以丢弃的副本。
    
    source_asset_path — Existing asset to copy. / MCP 的 source_asset_path，填写来源资产。
    new_asset_name — Name for the duplicate. / MCP 的 new_asset_name，填写副本名称。
    package_path — Destination package folder such as /Game/Effects. / MCP 的 package_path，填写 /Game/Effects 这类目标包目录。
    save_assets — Save modified assets when true. / MCP 的 save_assets，为 true 时保存修改后的资产。
    Returns: The duplicate asset_path, package and saved status. / 返回副本的 asset_path、package 和 saved 状态。"""
    return await get_connection().send_command(
        "MCP_EffectDuplicateAsset",
        {
            "SourceAssetPath": source_asset_path,
            "NewAssetName": new_asset_name,
            "PackagePath": package_path,
            "bSaveAssets": save_assets,
        },
    )


@mcp.tool()
async def batch_fx_read_renderer_defaults(target_class_path: str) -> Dict[str, Any]:
    """Reads inherited defaults for a Batch FX renderer / 读取批量特效渲染器的默认值。
    A Niagara system can be correct while a renderer class still points at the wrong template or channel. Read the class default object to check which connection a new actor would inherit. / Niagara 系统本身正确，渲染器类仍可能指向错误的模板或通道。读类默认对象才能确认新 Actor 会继承哪组连接。
    
    
    ### Usage / 用法
    Pass target_class_path and read the renderer's inherited Niagara template, channel and batch settings before updating them. / 填写 target_class_path，在更新前查看这一渲染器类的 Niagara 模板、数据通道和批处理默认值。
    
    target_class_path — Blueprint or class path resolving to a MassBattle FX renderer. / MCP 的 target_class_path，填写 MassBattle 特效渲染器的蓝图或类路径。
    Returns: defaults containing the Niagara system, Burst channel, subtype, batch size and cooldown. / 返回 defaults，包含 Niagara 系统、Burst 通道、子类型、批大小和冷却时间。"""
    return await get_connection().send_command(
        "MCP_BatchFxReadRendererDefaults",
        {"TargetClassPath": target_class_path},
    )


@mcp.tool()
async def batch_fx_set_renderer_defaults(
    target_class_path: str,
    niagara_system_path: str,
    ndc_burst_fx_path: str,
    subtype: int,
    render_batch_size: int = 2048,
    pooling_cooldown: float = 3.0,
    save_assets: bool = True,
) -> Dict[str, Any]:
    """Updates the defaults inherited from a Batch FX renderer class / 更新批量特效渲染器类的默认设置。
    Assigning a system on one actor would leave all newly created instances using the old defaults. This call changes the Batch FX renderer class defaults used by those future instances. / 只改一个 Actor 的模板，之后新建的实例仍会继承旧配置。这个入口写的是 Batch FX 渲染器类默认值，供之后创建的实例继承。
    
    
    ### Usage / 用法
    Pass target_class_path and the Niagara or channel paths and settings to update. For render_batch_size supply a positive value to change it. Negative subtype or pooling_cooldown values preserve those settings. / 填写 target_class_path，再给出需要更新的 Niagara、通道路径及设置。render_batch_size 用正值更新，subtype 和 pooling_cooldown 传负值沿用已存值。
    
    target_class_path — Renderer Blueprint or class to edit. / MCP 的 target_class_path，填写要改的渲染器蓝图或类。
    niagara_system_path — Selects a Niagara system. An empty string preserves the current reference. / MCP 的 niagara_system_path。填写系统路径，空字符串沿用当前引用。
    ndc_burst_fx_path — Selects a Niagara Data Channel asset. An empty string preserves the current channel. / MCP 的 ndc_burst_fx_path。填写 Niagara 数据通道路径，空字符串沿用当前通道。
    subtype — Use a negative value to retain the subtype index. / MCP 的 subtype，负值沿用当前子类型索引。
    render_batch_size — Positive batch size. Nonpositive values retain the setting. / MCP 的 render_batch_size，正值设置批大小，非正值沿用。
    pooling_cooldown — Cooldown in seconds. A negative value retains the setting. / MCP 的 pooling_cooldown，单位秒，负值沿用。
    save_assets — Save modified assets when true. / MCP 的 save_assets，为 true 时保存修改后的资产。
    Returns: The effective renderer defaults and save result. / 返回实际生效的渲染器默认值和保存结果。"""
    return await get_connection().send_command(
        "MCP_BatchFxSetRendererDefaults",
        {
            "TargetClassPath": target_class_path,
            "NiagaraSystemPath": niagara_system_path,
            "NdcBurstFxPath": ndc_burst_fx_path,
            "SubType": subtype,
            "RenderBatchSize": render_batch_size,
            "PoolingCooldown": pooling_cooldown,
            "bSaveAssets": save_assets,
        },
    )


@mcp.tool()
async def niagara_get_api_status() -> Dict[str, Any]:
    """Checks the available Niagara inspection and editing tools / 查询当前可用的 Niagara 检查和编辑工具。
    The bridge can be reachable on 5.6 and 5.7 while this API's editor implementation is unavailable. Check Niagara capability separately before sending a graph request. / 5.6 和 5.7 的桥接可以连上，但这组 Niagara 编辑接口要求 5.8。准备发图编辑请求时，需要单独确认这组能力。
    
    
    ### Usage / 用法
    Call without arguments to check availability before editing. The Niagara tools are available in Unreal Engine 5.8 and later. / 无需传参。编辑前用它检查可用性，这组 Niagara 工具要求 Unreal Engine 5.8 或更高版本。
    
    Returns: The API version, tool list and parameter names. / 返回 API 版本、工具列表和参数名。"""
    return await get_connection().send_command("MCP_NiagaraGetApiStatus")


@mcp.tool()
async def niagara_query(query: Any) -> Dict[str, Any]:
    """Finds Niagara systems by name or asset path / 按名称或路径查找 Niagara 系统。
    The narrower query fixes the asset class to NiagaraSystem. The general effect asset query is useful when a search also needs materials or other effect dependencies. / 这里把检索类型固定成 NiagaraSystem。若同一轮还要查材质等依赖，可以用通用特效资产检索覆盖。
    
    
    ### Usage / 用法
    Use query.root to select a content branch, query.query for a name or path fragment, and query.limit to cap the systems returned. / 用 query.root 指定内容目录，query.query 匹配名称或路径片段，query.limit 限制返回多少个系统。
    
    query — Set query, root or path, and limit. / MCP 的 query，设置 query、root 或 path 以及 limit。
    Returns: System names and paths, matched before the limit and returned after it. / 返回系统名称和路径，matched 为总匹配数，returned 为实际返回数。"""
    return await get_connection().send_command("MCP_NiagaraQuery", {"QueryJson": _json_arg(query)})


@mcp.tool()
async def niagara_read_summary(system_path: str, options: Any = None) -> Dict[str, Any]:
    """Reads a Niagara system's emitters, renderers and parameters / 查看 Niagara 系统的发射器、渲染器和参数。
    A first inspection needs the emitter, renderers and User parameters to choose which layer to examine. It can get those names without pulling all reflected property and graph data. / 初次排查要先知道哪一层发射器和渲染器对应效果，再查有哪些 User 参数能调整。摘要先给这些名称，节省读取整张图和全部反射属性。
    
    
    ### Usage / 用法
    Pass system_path to see emitters, renderers and exposed parameters. Set options.include_modules=true when choosing which call nodes to inspect next. / 填写 system_path 查看发射器、渲染器和公开参数。还需了解模块概况时，开启 options.include_modules，再选择要深入检查的节点。
    
    system_path — Object path of the Niagara system. / MCP 的 system_path，填写 Niagara 系统对象路径。
    options — include_modules adds function-call module summaries. / MCP 的 options，include_modules 增加函数调用模块摘要。
    Returns: The system summary and requested module information. / 返回系统摘要和所请求的模块信息。"""
    return await get_connection().send_command(
        "MCP_NiagaraReadSummary",
        {"SystemPath": system_path, "OptionsJson": _json_arg(options)},
    )


@mcp.tool()
async def niagara_read_module(system_path: str, selector: Any) -> Dict[str, Any]:
    """Reads a Niagara module and its pins / 读取 Niagara 模块与引脚。
    The same module asset can be called several times, each with its own input values. This view resolves one call node so a pin edit addresses that instance. / 同一模块资产可以被多次调用，各次输入值不同。这个入口读取一个调用节点，方便改的是指定实例的引脚。
    
    
    ### Usage / 用法
    Pass system_path and select a particular instance with selector.node_guid or the emitter and module name. Use the returned pins when setting defaults or locating graph links. / 填写 system_path，用 selector.node_guid 或发射器和模块名定位具体实例。返回的引脚可用于修改默认值或查看连线。
    
    system_path — Object path of the Niagara system. / MCP 的 system_path，填写 Niagara 系统对象路径。
    selector — Select emitter, module or function_name, node_guid, or module_index. / MCP 的 selector，可按 emitter、module 或 function_name、node_guid 或 module_index 选中节点。
    Returns: The matching module and pins, or an error if no node matches. / 返回模块及引脚，找不到匹配节点时返回错误。"""
    return await get_connection().send_command(
        "MCP_NiagaraReadModule",
        {"SystemPath": system_path, "SelectorJson": _json_arg(selector)},
    )


@mcp.tool()
async def effect_discard_unsaved_duplicate(asset_path: str) -> Dict[str, Any]:
    """Removes an unsaved effect copy created in this editor session / 清理本次编辑器会话创建的未保存特效副本。
    A conversion that fails should be able to abandon its unsaved candidate. The duplicate tracker identifies which working asset can be discarded safely. / 转换失败时需要丢掉这次的试验成品。复制记录用来确认哪份未保存资产属于这次工作。
    
    
    ### Usage / 用法
    Pass the asset_path returned by effect_duplicate_asset while it is still unsaved and tracked by this editor session. / 将 effect_duplicate_asset 返回的 asset_path 传进来，适用于本次编辑器会话仍在跟踪的未保存副本。
    
    asset_path — Exact duplicate path returned by effect_duplicate_asset. / MCP 的 asset_path，填写 effect_duplicate_asset 返回的准确副本路径。
    Returns: Asset and package identity, discarded status and deleted_count. / 返回资产和包身份、discarded 状态及 deleted_count。"""
    return await get_connection().send_command(
        "MCP_EffectDiscardUnsavedDuplicate",
        {"AssetPath": asset_path},
    )


@mcp.tool()
async def niagara_read_graph(system_path: str, selector: Any = None) -> Dict[str, Any]:
    """Reads Niagara graph topology with stable node and pin identifiers / 读取 Niagara 图结构及稳定的节点和引脚标识。
    A module list cannot tell whether a value reaches its consumer. The graph view returns actual edges and the IDs needed to trace or rewire those connections. / 模块都在也不代表值能传到使用者。读图能取到实际边和端点 ID，用来追数据流或精确改接。
    
    
    ### Usage / 用法
    Pass a system or NiagaraScript path. Use selector.scope, emitter and usage to narrow the stages. Request node, pin, stack-input or compile data as needed for the edit. / 填写系统或 NiagaraScript 的路径。用 selector.scope、emitter 和 usage 缩小阶段。按编辑需要选择节点、引脚、堆栈输入和编译数据。
    
    system_path — NiagaraSystem or supported NiagaraScript object path. / MCP 的 system_path，填写 Niagara 系统或受支持的 Niagara 脚本对象路径。
    selector — Set graph scope and include_nodes, include_pins, include_stack_inputs, include_compile_state, or max_nodes. / MCP 的 selector，设置图范围及 include_nodes、include_pins、include_stack_inputs、include_compile_state 或 max_nodes。
    Returns: The selected graphs, node and pin details, links, and requested compile information. / 返回所选图、节点和引脚详情、连线及所请求的编译信息。
    
    ### Selecting a script stage / 如何定位脚本阶段
    To inspect one emitter's particle-spawn stage, set scope=emitter, emitter to its name, and script_usage=ParticleSpawnScript. The resulting node and pin IDs can identify the endpoints of a later edit. / 查看指定发射器的粒子生成阶段时，将 scope 设为 emitter，emitter 填发射器名称，script_usage 设为 ParticleSpawnScript。返回的节点和引脚 ID 可用于后续定位编辑端点。
    
    ### Inspect which stages connect a system or emitter / 读取系统或发射器的图
    Give a NiagaraSystem object path in system_path. selector.scope, selector.emitter and selector.usage narrow the graph stages. Request include_stack_inputs for the effective module input values. include_nodes, include_pins and max_nodes control the graph detail returned. / system_path 填 NiagaraSystem 对象路径。用 selector.scope、selector.emitter 和 selector.usage 缩小到目标阶段。要看模块实际使用的输入时，开启 include_stack_inputs，图节点和引脚的详细程度可用 include_nodes、include_pins、max_nodes 控制。
    
    ### Inspect how a reusable script works / 读取独立脚本资产的图
    Give a NiagaraScript object path in system_path to inspect its own nodes and links, for instance when checking how a reusable module calculates a value. Effective stack inputs belong to a system instance, so this result has stack_inputs_available=false. / system_path 填 NiagaraScript 对象路径，可读取这个脚本自己的节点与连线，例如追查可复用模块怎样算出一个值。生效的堆栈输入来自系统实例，因此此处返回 stack_inputs_available=false。"""
    return await get_connection().send_command(
        "MCP_NiagaraReadGraph",
        {"SystemPath": system_path, "SelectorJson": _json_arg(selector)},
    )


@mcp.tool()
async def niagara_compare_systems(
    source_system_path: str,
    target_system_path: str,
    options: Any = None,
) -> Dict[str, Any]:
    """Compares the content of a reference and a target Niagara system / 比较参考和目标 Niagara 系统的内容。
    A duplicate should preserve its source, while a translation deliberately changes selected parts. Comparison modes use those different expectations when identifying unexpected loss. / 原样复制应保留源内容，适配则允许计划内的改变。两种对比模式按不同的保留目标找意外丢失的内容。
    
    
    ### Usage / 用法
    Pass source_system_path and target_system_path. Select options.mode=exact for a duplicate or translation for an adaptation. Check the structural differences and compilation report. / 填写 source_system_path 和 target_system_path。复制校验选 options.mode=exact，适配校验选 translation，再查看结构差异和编译结果。
    
    source_system_path — Source system to use as the reference. / MCP 的 source_system_path，填写参考系统。
    target_system_path — A different system to compare. / MCP 的 target_system_path，填写另一个待比较系统。
    options — Choose exact or translation with mode and set require_ready_to_run, require_no_compile_errors, or require_no_warnings as needed. / MCP 的 options。mode 取 exact 或 translation，并按需设置 require_ready_to_run、require_no_compile_errors 或 require_no_warnings。
    Returns: Preservation findings, emitter and renderer counts, graph link changes and compile readiness. / 返回保留性发现、发射器与渲染器数量、连线变化及编译就绪情况。
    
    ### Check that a duplicate preserves its source / 逐项核对副本
    Set options.mode=exact when the target should match the source. The tool compares source-neutral fingerprints, so owning asset paths can differ while the effect structure is checked for a match. / 目标应当保留原特效时，设 options.mode=exact。工具比较去掉资产自身路径差异的内容指纹，两份资产可位于不同位置，仍能逐项核对特效结构。
    
    ### Check that an adaptation retains the intended behavior / 核对适配后应保留的行为
    Set options.mode=translation when changes such as adding modules are expected. The preservation report identifies missing source structures and unexpected removed links. require_ready_to_run, require_no_compile_errors and require_no_warnings control the separate compile checks. / 预期会有新增模块等改动时，选 options.mode=translation。保留性报告指出源结构缺失以及意外移除的连线。require_ready_to_run、require_no_compile_errors 和 require_no_warnings 控制另外的编译检查。"""
    return await get_connection().send_command(
        "MCP_NiagaraCompareSystems",
        {
            "SourceSystemPath": source_system_path,
            "TargetSystemPath": target_system_path,
            "OptionsJson": _json_arg(options),
        },
    )


@mcp.tool()
async def niagara_read_all(system_path: str, options: Any = None) -> Dict[str, Any]:
    """Reads the reflected properties and function-call modules of a system / 读取系统的反射属性和函数调用模块。
    A summary locates the relevant emitter or renderer. A reflected patch still needs the exact property name and current value, which this full read supplies. / 摘要能定位发射器和渲染器。准备反射属性补丁时还要确切字段名和原值，这由完整读取提供。
    
    
    ### Usage / 用法
    Pass system_path and use options.max_properties to limit reflected values per object. Find exact property names and current values before a targeted write. / 填写 system_path，用 options.max_properties 控制每个对象返回的反射属性数量。局部写入前用它查属性的实际名称和原值。
    
    system_path — Object path of the Niagara system. / MCP 的 system_path，填写 Niagara 系统对象路径。
    options — Use max_properties to cap the reflected properties per object. / MCP 的 options，max_properties 限制每个对象的反射属性数量。
    Returns: The summary, property data and detailed modules and pins. / 返回摘要、属性数据及模块和引脚详情。"""
    return await get_connection().send_command(
        "MCP_NiagaraReadAll",
        {"SystemPath": system_path, "OptionsJson": _json_arg(options)},
    )


@mcp.tool()
async def niagara_export_text(system_path: str, options: Any = None) -> Dict[str, Any]:
    """Exports Niagara system structure as comparable text / 将 Niagara 系统结构导出为可比较文本。
    System changes can span several editing sessions. A deterministic text artifact lets a reviewer compare selected structures across those sessions. / 系统改动可能跨多次编辑。顺序固定的文本为不同会话之间保留了一份可比对的结构快照。
    
    
    ### Usage / 用法
    Pass system_path and choose options.write_file for a disk snapshot. Compare snapshots taken on either side of a conversion. / 填写 system_path，用 options.write_file 决定是否落盘。适配前后分别导出一次，可以对照快照。
    
    system_path — Object path of the Niagara system. / MCP 的 system_path，填写 Niagara 系统对象路径。
    options — Set write_file to save the text to disk. / MCP 的 options，用 write_file 将文本写入文件。
    Returns: Summary, detailed modules and text, with text_path if written. / 返回摘要、模块详情与文本，落盘时带 text_path。"""
    return await get_connection().send_command(
        "MCP_NiagaraExportText",
        {"SystemPath": system_path, "OptionsJson": _json_arg(options)},
    )


@mcp.tool()
async def niagara_merge_write(system_path: str, patch: Any, save_assets: bool = False) -> Dict[str, Any]:
    """Patches selected properties on a Niagara system, emitter or renderer / 修改 Niagara 系统、发射器或渲染器的选定属性。
    Changing an existing renderer's reflected setting is a property edit. It can target just that property without rebuilding the stack or replacing the renderer. / 调整已有渲染器的反射设置，只需定位并写入那个属性，堆栈和渲染器对象可以继续沿用。
    
    
    ### Usage / 用法
    Pass system_path and set patch.target to system, emitter_data or renderer. Give property or path and the new value. For several edits, supply patch.patches. / 填写 system_path，将 patch.target 设为 system、emitter_data 或 renderer，并给出 property 或 path 及新值。需要多条时放到 patch.patches。
    
    system_path — Object path of the Niagara system. / MCP 的 system_path，填写 Niagara 系统对象路径。
    patch — Supply one object or an array in patches. Each patch supplies target, property or path, and value_text or value. / MCP 的 patch，可传单个对象或 patches 数组。每条填写 target、property 或 path，以及 value_text 或 value。
    save_assets — Save the changed assets when true. / MCP 的 save_assets，为 true 时保存被修改的资产。
    Returns: Resolved targets, changed values, errors and saved state. / 返回解析目标、前后值、错误与保存状态。
    
    ### Edit a setting shared by the system / 修改系统级属性
    Set patch.target=system and supply a reflected property and its value. This form addresses configuration owned by the Niagara system itself. / 设 patch.target=system，填写系统对象上要写的反射属性和值，用于整个 Niagara 系统拥有的配置。
    
    ### Edit the simulation settings of one emitter / 修改一个发射器的模拟属性
    Set patch.target=emitter_data, supply patch.emitter and give the selected property and value. Use the system summary to identify the emitter before targeting its editable data. / 设 patch.target=emitter_data，填写 patch.emitter 和要改的属性和值。先在系统摘要里确认发射器，再更新它的可编辑数据。
    
    ### Edit how one renderer draws the emitter / 修改一个渲染器的显示属性
    Set patch.target=renderer and supply patch.emitter and the zero-based patch.renderer_index along with the property and value. Use a patches list to apply several targeted reflected-property changes in one call. / 设 patch.target=renderer，填写 patch.emitter、从 0 开始的 patch.renderer_index，以及属性和值。多条反射属性修改可放在 patches 列表中一次提交。"""
    return await get_connection().send_command(
        "MCP_NiagaraMergeWrite",
        {"SystemPath": system_path, "PatchJson": _json_arg(patch), "bSaveAssets": save_assets},
    )


@mcp.tool()
async def niagara_set_module_pin(
    system_path: str,
    selector: Any,
    pin_name: str,
    value_text: str,
    save_assets: bool = True,
) -> Dict[str, Any]:
    """Sets the default value of a named module pin / 设置指定模块引脚的默认值。
    An unlinked input uses a typed default. The pin writer changes that default, whereas feeding it a value from another node is a graph edit. / 未连线输入使用引脚自己的默认值。改这个常量用引脚写入器，从其他节点取值则需要改图。
    
    
    ### Usage / 用法
    Pass system_path, a module selector, pin_name and value_text. Use it for the constant on an unlinked input. To change wiring or bind a stack input, use niagara_apply_graph_edit. / 填写 system_path、模块 selector、pin_name 和 value_text，用于调整未连线输入的常量。需要改线或绑定堆栈输入时用 niagara_apply_graph_edit。
    
    system_path — Object path of the Niagara system. / MCP 的 system_path，填写 Niagara 系统对象路径。
    selector — Identify a node via emitter, module name, node_guid or module_index. Set allow_linked or allow_output only for the intended cases. / MCP 的 selector。用 emitter、模块名、node_guid 或 module_index 定位节点，按需设置 allow_linked 或 allow_output。
    pin_name — Exact pin name returned by inspection. / MCP 的 pin_name，填写检查结果中的准确引脚名。
    value_text — New default in the pin's import format. / MCP 的 value_text，按引脚导入格式填写新默认值。
    save_assets — Save the changed assets when true. / MCP 的 save_assets，为 true 时保存被修改的资产。
    Returns: Target, before and after defaults, link count and saved state. / 返回目标、默认值前后对比、连接数和保存状态。"""
    return await get_connection().send_command(
        "MCP_NiagaraSetModulePin",
        {
            "SystemPath": system_path,
            "SelectorJson": _json_arg(selector),
            "PinName": pin_name,
            "ValueText": value_text,
            "bSaveAssets": save_assets,
        },
    )


@mcp.tool()
async def niagara_apply_graph_edit(
    system_path: str,
    edit: Any,
    save_assets: bool = False,
) -> Dict[str, Any]:
    """Applies ordered edits to a Niagara graph and checks the result / 按顺序编辑 Niagara 图并检查结果。
    A conversion may need to insert a node and wire it immediately. The ordered operation list gives later steps access to the node created earlier in the same edit. / 转换时可能刚插入一个节点就要接线。操作列表按顺序执行，使后续步骤能直接引用本次刚插进去的节点。
    
    
    ### Usage / 用法
    Pass system_path and list ordered steps in edit.operations. Select each op from the operation descriptions, then inspect the compile and preservation reports before requesting a save. / 填写 system_path，将有先后顺序的步骤放入 edit.operations。每项按详情里的 op 填字段。检查编译和保留性报告后再保存。
    
    system_path — Object path of the Niagara system. / MCP 的 system_path，填写 Niagara 系统对象路径。
    edit — Supply operations (or edits), with an op or type and each operation's target fields. Optional validation selects preservation checks. / MCP 的 edit，填写 operations 或 edits，给出 op 或 type 及操作目标字段。validation 可选择保留性检查。
    save_assets — Save the changed assets when true. / MCP 的 save_assets，为 true 时保存被修改的资产。
    Returns: Step outcomes, compile status, preservation findings and saved state. / 返回各步骤结果、编译状态、保留性发现及保存状态。
    
    ### Checking a change before committing it / 保存前如何核对
    Start from a graph read and use the returned IDs to address the exact node or pin. For a copy you are still checking, leave save_assets false, then inspect the compile output and compare it with the reference system. / 先读取图，用返回的 ID 定位具体节点或引脚。仍在检查副本时，将 save_assets 设为 false，然后查看编译输出并与参考系统对比。
    
    ### Validation only / 只检查系统
    Supply an empty operations list to compile the system and check it without applying graph operations. validation.require_no_warnings rejects compiler warnings. validation.require_ready_to_run checks whether the compiled system is ready to run. / operations 留空列表，编译系统并执行校验。validation.require_no_warnings 要求无编译警告，validation.require_ready_to_run 检查编译后的系统能否运行。
    
    ### Selecting a graph, node or pin / 定位图、节点和引脚
    For insertions, graph.scope and graph.usage select a stage. For an emitter stage supply graph.emitter. Use graph.usage_id or graph.output_node_guid to distinguish multiple stages of the same usage. An existing node is addressed by node_guid. A node inserted earlier in this call is addressed by operation, matching the insert's id. For a pin on that node, supply pin, pin_id or persistent_guid. direction can distinguish input and output pins with the same name. / 插入节点时，用 graph.scope 和 graph.usage 选择阶段，发射器阶段还需 graph.emitter。同一用途有多个阶段时，用 graph.usage_id 或 graph.output_node_guid 区分。已有节点用 node_guid 定位，本次较早插入的节点用 operation 指向插入步骤的 id。用 pin、pin_id 或 persistent_guid 定位引脚，同名的输入与输出可用 direction 区分。
    
    ### copy_emitter_from_system / 复制发射器（copy_emitter_from_system）
    Supply source_system and source_emitter to copy an editable emitter from another system. new_emitter_name sets its name in the destination, which must be unused. The result identifies the new emitter and leaves the source asset intact. / 填写 source_system 和 source_emitter，从另一个系统复制可编辑的发射器。可用 new_emitter_name 指定目标系统中尚未使用的名字。结果包含新发射器信息，源资产保留原样。
    
    ### add_user_parameter / 添加普通用户参数（add_user_parameter）
    Supply name and value_type. Set default to initialise the parameter to a value of that type. For example, name User.Scale, value_type float and default 1 set a scale that the effect caller can later override. A name already assigned to a different type is rejected. / 填写 name 和 value_type，可用 default 设置该类型的初始值。例如 name 为 User.Scale、value_type 为 float、default 为 1，特效调用方就可以覆写这个缩放值。已有同名参数的类型必须一致。
    
    ### add_user_data_interface / 添加数据接口参数（add_user_data_interface）
    Supply name and data_interface_class. Use properties for the interface's reflected settings, such as the channel used by a data-channel reader. The operation sets up the default interface instance. It requires a valid interface class and a matching type if the parameter already exists. / 填写 name 和 data_interface_class，使用 properties 设置数据接口的反射属性，例如数据通道读取器读取的通道。操作会配置默认的数据接口实例。类必须是有效的 Niagara 数据接口，已有同名参数时类型必须一致。
    
    ### insert_module / 插入现有模块（insert_module）
    Supply module_asset and the destination graph. index is a zero-based stack position or -1 to append. suggested_name can set the inserted module's suggested name. Give the insert an id so subsequent operations in this call can address its node. / 填写 module_asset 和目标图。index 为从 0 开始的堆栈位置，传 -1 放到末尾。suggested_name 可指定模块的建议名称。设置 id 后，本次调用中靠后的步骤就可以引用新模块节点。
    
    ### insert_assignment / 插入变量赋值（insert_assignment）
    Choose the destination graph and give a nonempty targets list. For each target use name, value_type and optionally default_value in the Niagara text format for that type. Each variable name may occur once. index is a zero-based stack position or -1 to append. id lets later steps reference the resulting assignment node. / 选择目标图，给出至少一项 targets。每项填写 name 和 value_type，可用 default_value 给出该 Niagara 类型的文本值。每个变量名只出现一次。index 为从 0 开始的堆栈位置，传 -1 放到末尾。设置 id 后，后续步骤可引用新建的赋值节点。
    
    ### connect_pins / 连接一对引脚（connect_pins）
    Supply from for an output pin and to for an input pin in the same graph. replace=true authorises replacing an existing link on to. break_source=true also breaks the output pin's existing links. The graph schema must accept the requested connection. / 用 from 指定输出引脚，用 to 指定同一张图的输入引脚。replace=true 允许替换 to 上已有的连线，break_source=true 还会断开输出引脚原有连线。连线必须符合 Niagara 图的规则。
    
    ### disconnect_pins / 断开指定的一条连线（disconnect_pins）
    Supply from and to to remove the link between those two pins. Other links on the pins remain in place. / 填写 from 和 to，断开这一对引脚之间的连线。两个引脚上的其他连接照常保留。
    
    ### disconnect_pin / 断开某个引脚的全部连线（disconnect_pin）
    Supply pin_ref to clear every link on that pin. / 用 pin_ref 指定引脚，断开该引脚的全部连线。
    
    ### rewire_pin / 在现有连线中插入节点（rewire_pin）
    Supply target for an input with exactly one incoming link, through_input for the inserted node's free input and through_output for its output. All pins must be in the same graph. The source is routed through the new pins. If reconnection fails, the operation restores the original link. / 用 target 指定当前恰有一条连入线的输入引脚，用 through_input 和 through_output 指定插入节点的空闲输入及输出。所有引脚必须在同一图中。原输出经过新节点接到 target，连接失败时恢复原连线。
    
    ### set_stack_input / 设置一个堆栈输入（set_stack_input）
    Identify the module with node. Choose the input with input, or give input_name_stack to descend through a nested dynamic input. Supply a value with one of the value modes below. The result identifies the edited module and input. / 用 node 定位模块，用 input 指定输入名。要进入嵌套的动态输入时，填写 input_name_stack。value 按下方的一种取值方式填写。结果标明修改的是哪个模块、哪个输入。
    
    ### set_stack_inputs / 一次设置同一模块的多个堆栈输入（set_stack_inputs）
    Identify the module once with node. Supply inputs, each with input or input_name_stack and its own value. The report identifies which list entry failed if an input cannot be applied. / 用 node 定位一次模块。inputs 的每项填写 input 或 input_name_stack，再填写该项自己的 value。若某个输入无法写入，报告会指出失败的是列表中的哪一项。
    
    ### Stack input value modes / 堆栈输入的五种取值方式
    Set value.mode to local to write value.literal, value.value, value.value_text or value.enum_name. Use linked_parameter with value.name to read a Niagara parameter. Use hlsl with value.expression on an input that accepts HLSL. Use dynamic_input with value.asset for a Niagara dynamic-input script. Use data_interface with value.properties to set the data interface's reflected properties. / value.mode 为 local 时，用 value.literal、value.value、value.value_text 或 value.enum_name 设置常量或枚举。linked_parameter 用 value.name 读取 Niagara 参数。hlsl 用 value.expression 给支持 HLSL 的输入设置表达式。dynamic_input 用 value.asset 提供 Niagara 动态输入脚本。data_interface 用 value.properties 设置数据接口的反射属性。
    
    ### set_module_enabled / 启用或禁用堆栈模块（set_module_enabled）
    Identify a module with node and set enabled. enable_module and disable_module are equivalent forms with the state implied by the operation name. / 用 node 定位模块并填写 enabled。也可直接使用 enable_module 或 disable_module，由操作名决定开关状态。"""
    return await get_connection().send_command(
        "MCP_NiagaraApplyGraphEdit",
        {"SystemPath": system_path, "EditJson": _json_arg(edit), "bSaveAssets": save_assets},
    )


@mcp.tool()
async def niagara_batch_translate(
    manifest: Any,
    apply: bool = False,
    save_assets: bool = True,
) -> Dict[str, Any]:
    """Reuse the source-read, duplicate, graph-edit and comparison operations for each effect in a batch.

    Preview (apply=False): supply manifest.items with 1–256 entries. Each entry needs
    source_system_path, new_asset_name and package_path under /Game/. Set id to
    identify the item in the report. The preview resolves the sources and destinations.

    Execute (apply=True): create the destination copies, apply each item's
    edit.operations and check the result using its comparison settings. An empty
    operations list checks the copied graph. save_assets saves successful copies.
    Set manifest.stop_on_error=False to process independent items after a failure.
    Requires Unreal Engine 5.8 or later.
    """
    status = await get_connection().send_command("MCP_NiagaraGetApiStatus")
    if not status.get("success"):
        return status
    if isinstance(manifest, str):
        try:
            manifest = json.loads(manifest)
        except Exception as exc:
            return {"success": False, "error": f"Manifest is not valid JSON: {exc}"}
    if not isinstance(manifest, dict):
        return {"success": False, "error": "Manifest must be a JSON object."}

    schema = manifest.get("schema", "massbattle.niagara.translation_manifest.v1")
    if schema != "massbattle.niagara.translation_manifest.v1":
        return {"success": False, "error": f"Unsupported manifest schema: {schema}"}
    items = manifest.get("items")
    if not isinstance(items, list) or not items:
        return {"success": False, "error": "Manifest requires a non-empty items array."}
    if len(items) > 256:
        return {"success": False, "error": "Manifest items is limited to 256 entries."}

    stop_on_error = bool(manifest.get("stop_on_error", True))
    preflight: list[Dict[str, Any]] = []
    preflight_errors: list[Dict[str, Any]] = []
    seen_ids: set[str] = set()
    seen_targets: set[str] = set()

    for index, raw_item in enumerate(items):
        item_errors: list[str] = []
        if not isinstance(raw_item, dict):
            preflight_errors.append({"index": index, "errors": ["item must be an object"]})
            continue

        item_id = str(raw_item.get("id") or f"item_{index:03d}")
        source = raw_item.get("source_system_path")
        new_name = raw_item.get("new_asset_name")
        package_path = raw_item.get("package_path")
        edit = raw_item.get("edit", {"operations": []})
        comparison = raw_item.get("comparison", {})
        if isinstance(edit, str):
            try:
                edit = json.loads(edit)
            except Exception as exc:
                item_errors.append(f"edit is not valid JSON: {exc}")
        if isinstance(comparison, str):
            try:
                comparison = json.loads(comparison)
            except Exception as exc:
                item_errors.append(f"comparison is not valid JSON: {exc}")

        if item_id in seen_ids:
            item_errors.append(f"duplicate id: {item_id}")
        seen_ids.add(item_id)
        if not isinstance(source, str) or not source.strip():
            item_errors.append("source_system_path is required")
        if not isinstance(new_name, str) or not new_name.strip():
            item_errors.append("new_asset_name is required")
        if not isinstance(package_path, str) or not package_path.startswith("/Game/"):
            item_errors.append("package_path must start with /Game/")
        if not isinstance(edit, dict) or not isinstance(edit.get("operations"), list):
            item_errors.append("edit must be an object with an operations array")
        if not isinstance(comparison, dict):
            item_errors.append("comparison must be an object")

        target = ""
        if isinstance(new_name, str) and isinstance(package_path, str):
            package_path = package_path.rstrip("/")
            target = f"{package_path}/{new_name}.{new_name}"
            if target in seen_targets:
                item_errors.append(f"duplicate target: {target}")
            seen_targets.add(target)
            if source == target:
                item_errors.append("source and target must be different assets")

        source_read: Dict[str, Any] = {}
        target_read: Dict[str, Any] = {}
        if not item_errors:
            source_read = await get_connection().send_command(
                "MCP_NiagaraReadSummary",
                {"SystemPath": source, "OptionsJson": '{"include_modules":false}'},
            )
            if not source_read.get("success"):
                item_errors.append(f"source read failed: {source_read.get('error', source_read)}")
            else:
                target_read = await get_connection().send_command(
                    "MCP_NiagaraReadSummary",
                    {"SystemPath": target, "OptionsJson": '{"include_modules":false}'},
                )
                if target_read.get("success"):
                    item_errors.append(f"target already exists: {target}")

        record = {
            "index": index,
            "id": item_id,
            "source": source,
            "target": target,
            "edit": edit,
            "comparison": comparison,
            "source_ready_to_run": source_read.get("ready_to_run"),
            "errors": item_errors,
        }
        preflight.append(record)
        if item_errors:
            preflight_errors.append({"index": index, "id": item_id, "errors": item_errors})

    if preflight_errors or not apply:
        return {
            "success": not preflight_errors,
            "schema": schema,
            "apply_requested": apply,
            "mutated": False,
            "item_count": len(items),
            "preflight": preflight,
            "errors": preflight_errors,
        }

    results: list[Dict[str, Any]] = []

    async def discard_failed_duplicate(result: Dict[str, Any], target: str) -> None:
        cleanup = await get_connection().send_command(
            "MCP_EffectDiscardUnsavedDuplicate",
            {"AssetPath": target},
        )
        result["cleanup"] = cleanup

    for item in preflight:
        result: Dict[str, Any] = {
            "index": item["index"],
            "id": item["id"],
            "source": item["source"],
            "target": item["target"],
            "success": False,
            "saved": False,
        }
        duplicate = await get_connection().send_command(
            "MCP_EffectDuplicateAsset",
            {
                "SourceAssetPath": item["source"],
                "NewAssetName": item["target"].rsplit("/", 1)[-1].split(".", 1)[0],
                "PackagePath": item["target"].rsplit("/", 1)[0],
                "bSaveAssets": False,
            },
        )
        result["duplicate"] = duplicate
        if not duplicate.get("success"):
            result["error"] = f"duplicate failed: {duplicate.get('error', duplicate)}"
            results.append(result)
            if stop_on_error:
                break
            continue

        target = duplicate.get("asset_path", item["target"])
        clone_compare = await get_connection().send_command(
            "MCP_NiagaraCompareSystems",
            {
                "SourceSystemPath": item["source"],
                "TargetSystemPath": target,
                # Asset duplication is intentionally unsaved and may not have entered Niagara's
                # compile queue yet.  This gate proves source-neutral structural identity; the
                # following graph-edit barrier compiles and enforces ready-to-run before save.
                "OptionsJson": '{"mode":"exact","require_ready_to_run":false}',
            },
        )
        result["clone_comparison"] = clone_compare
        if not clone_compare.get("success"):
            result["error"] = "duplicate is not an exact source-neutral clone"
            await discard_failed_duplicate(result, target)
            results.append(result)
            if stop_on_error:
                break
            continue

        edit_result = await get_connection().send_command(
            "MCP_NiagaraApplyGraphEdit",
            {
                "SystemPath": target,
                "EditJson": _json_arg(item["edit"]),
                "bSaveAssets": False,
            },
        )
        result["edit"] = edit_result
        if not edit_result.get("success"):
            result["error"] = f"graph edit failed: {edit_result.get('error', edit_result)}"
            await discard_failed_duplicate(result, target)
            results.append(result)
            if stop_on_error:
                break
            continue

        comparison = dict(item["comparison"])
        comparison.setdefault("mode", "translation")
        comparison.setdefault("require_ready_to_run", True)
        translation_compare = await get_connection().send_command(
            "MCP_NiagaraCompareSystems",
            {
                "SourceSystemPath": item["source"],
                "TargetSystemPath": target,
                "OptionsJson": _json_arg(comparison),
            },
        )
        result["translation_comparison"] = translation_compare
        if not translation_compare.get("success"):
            result["error"] = "translation did not satisfy the declared source-preservation policy"
            await discard_failed_duplicate(result, target)
            results.append(result)
            if stop_on_error:
                break
            continue

        if save_assets:
            save_result = await get_connection().send_command(
                "MCP_NiagaraApplyGraphEdit",
                {
                    "SystemPath": target,
                    "EditJson": '{"operations":[],"validation":{"require_ready_to_run":true}}',
                    "bSaveAssets": True,
                },
            )
            result["save"] = save_result
            if not save_result.get("success") or not save_result.get("saved"):
                result["error"] = f"save validation failed: {save_result.get('error', save_result)}"
                await discard_failed_duplicate(result, target)
                results.append(result)
                if stop_on_error:
                    break
                continue
            result["saved"] = True

        result["success"] = True
        results.append(result)

    failed = [item for item in results if not item.get("success")]
    return {
        "success": not failed and len(results) == len(items),
        "schema": schema,
        "apply_requested": True,
        "mutated": bool(results),
        "save_requested": save_assets,
        "item_count": len(items),
        "processed_count": len(results),
        "failed_count": len(failed),
        "results": results,
    }


@mcp.tool()
async def niagara_set_emitter_enabled(system_path: str, emitter_name: str, enabled: bool, save_assets: bool = True) -> Dict[str, Any]:
    """Sets whether the named Niagara emitter is enabled / 设置指定 Niagara 发射器是否启用。
    To isolate a layer, the caller needs to disable and later restore its emitter. The disable_emitter branch of niagara_delete exposes the same disabled-state change. / 逐层排查需要临时关掉一个发射器，再把它打开。niagara_delete 的 disable_emitter 分支也公开了同一个停用动作。
    
    
    ### Usage / 用法
    Pass system_path and emitter_name, then set enabled=false to pause the layer or true to restore it. / 填写 system_path 和 emitter_name。enabled=false 暂停这一层，true 恢复。
    
    system_path — Object path of the Niagara system. / MCP 的 system_path，填写 Niagara 系统对象路径。
    emitter_name — Exact emitter name in the system. / MCP 的 emitter_name，填写系统内准确的发射器名。
    enabled — Desired enabled state. / MCP 的 enabled，填写目标启用状态。
    save_assets — Save the changed assets when true. / MCP 的 save_assets，为 true 时保存被修改的资产。
    Returns: Previous and current enabled states, changed and saved. / 返回启用状态前后值、changed 和 saved。"""
    return await get_connection().send_command(
        "MCP_NiagaraSetEmitterEnabled",
        {
            "SystemPath": system_path,
            "EmitterName": emitter_name,
            "bEnabled": enabled,
            "bSaveAssets": save_assets,
        },
    )


@mcp.tool()
async def niagara_delete(system_path: str, delete_spec: Any, save_assets: bool = False) -> Dict[str, Any]:
    """Removes a renderer or user parameter, or disables an emitter / 移除渲染器或用户参数，或禁用发射器。
    Renderer removal, user-parameter removal and emitter disabling have different effects on what survives. The first two destroy data. The last is a second entry to the emitter's disabled state. / 删渲染器和删用户参数会移除数据。停用发射器保留其配置，且与 niagara_set_emitter_enabled 的关闭用法重复。
    
    
    ### Usage / 用法
    For a renderer pass delete_spec.type=renderer, emitter and renderer_index. For a user parameter use type=user_parameter and name. type=disable_emitter takes emitter. / 移除渲染器时填 delete_spec.type=renderer、emitter 和 renderer_index。移除用户参数时用 type=user_parameter 和 name。type=disable_emitter 需要 emitter。
    
    system_path — Object path of the Niagara system. / MCP 的 system_path，填写 Niagara 系统对象路径。
    delete_spec — Choose type=renderer with emitter and renderer_index, user_parameter with name, or disable_emitter with emitter. / MCP 的 delete_spec。renderer 需 emitter 和 renderer_index，user_parameter 需 name，disable_emitter 需 emitter。
    save_assets — Save the changed assets when true. / MCP 的 save_assets，为 true 时保存被修改的资产。
    Returns: The selected target, removed or changed status and saved state. / 返回处理目标、removed 或 changed 状态以及保存结果。
    
    ### Remove one particle display layer / 移除一个渲染器
    Set delete_spec.type=renderer and supply emitter and renderer_index. Use this when an emitter should keep simulating but should no longer draw through that renderer. / 设 delete_spec.type=renderer，填写 emitter 和 renderer_index。适合保留发射器模拟，同时取消其中一种显示方式。
    
    ### Remove a parameter exposed to callers / 移除一个公开参数
    Set delete_spec.type=user_parameter and supply name. Use the references from a graph read to decide which inputs must first change to use another value. / 设 delete_spec.type=user_parameter 并填写 name。先从图读取结果查参数的使用位置，就能确定哪些输入需要先改用其他值。
    
    ### Temporarily stop one particle simulation layer / 停用发射器
    Set delete_spec.type=disable_emitter and supply emitter. The emitter stays in the system and can be re-enabled with niagara_set_emitter_enabled. / 设 delete_spec.type=disable_emitter 并填写 emitter。发射器仍保存在系统里，之后可用 niagara_set_emitter_enabled 重新启用。"""
    return await get_connection().send_command(
        "MCP_NiagaraDelete",
        {"SystemPath": system_path, "DeleteJson": _json_arg(delete_spec), "bSaveAssets": save_assets},
    )


@mcp.tool()
async def niagara_add_sprite_renderer(
    system_path: str,
    emitter_name: str,
    renderer: Any,
    save_assets: bool = False,
) -> Dict[str, Any]:
    """Adds a sprite renderer to an existing Niagara emitter / 为已有 Niagara 发射器添加精灵渲染器。
    Particle simulation and display are separate in Niagara. A system can need its first sprite renderer, so this creates the renderer and its material binding before later property edits. / 粒子模拟与显示是分开的。发射器可能还没有用于显示的 Sprite 渲染器，这个入口先创建它和材质绑定，再由属性工具做后续修改。
    
    
    ### Usage / 用法
    Pass system_path, emitter_name and renderer.material. Supply bindings or visibility options when the emitter needs them, then check the compile result. / 填写 system_path、emitter_name 和 renderer.material。按发射器需要补充绑定或可见性配置，最后查看编译结果。
    
    system_path — Object path of the Niagara system. / MCP 的 system_path，填写 Niagara 系统对象路径。
    emitter_name — Exact emitter name in the system. / MCP 的 emitter_name，填写系统内准确的发射器名。
    renderer — Supply material and optionally material_user_parameter, enabled_user_parameter, sort_order and renderer_visibility. / MCP 的 renderer。指定 material，并按需设置 material_user_parameter、enabled_user_parameter、sort_order 和 renderer_visibility。
    save_assets — Save the changed assets when true. / MCP 的 save_assets，为 true 时保存被修改的资产。
    Returns: The new renderer and compilation report, with persistence or target errors. / 返回新渲染器、编译报告和保存结果，目标无效时给出错误。"""
    return await get_connection().send_command(
        "MCP_NiagaraAddSpriteRenderer",
        {
            "SystemPath": system_path,
            "EmitterName": emitter_name,
            "RendererJson": _json_arg(renderer),
            "bSaveAssets": save_assets,
        },
    )


if __name__ == "__main__":
    try:
        logger.info("Starting MassBattleEditorMCP server on stdio; Unreal bridge target %s:%s", UNREAL_HOST, UNREAL_PORT)
        mcp.run(transport="stdio")
    except Exception as exc:
        logger.exception("MassBattleEditorMCP server failed to start: %s", exc)
        print("MASSBATTLE_MCP_SERVER_START_FAILED")
