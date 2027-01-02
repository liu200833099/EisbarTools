/**
 * check-module-insights-sync.mjs — 三端内置模块统计目录单一事实源防遗漏门禁
 *
 * 自动校验：
 *   1. C++ MessageBridge.cpp::isCoreBuiltinPlugin 中的全部核心内置模块均已在
 *      UpdateChecker.cpp::kBuiltinModuleSpecs 中登记；
 *   2. 保留 Worker 的上游校验远端目录；EisbarTools 零遥测分支校验发送函数确实为空操作；
 *   3. UpdateChecker.h 的目录修订号严格一致，存在 Worker 时也校验其修订号。
 */
import fs from 'node:fs';
import path from 'node:path';
import { fileURLToPath } from 'node:url';

const SCRIPT_DIR = path.dirname(fileURLToPath(import.meta.url));
const REPO_ROOT = path.resolve(SCRIPT_DIR, '..', '..');

const ALIAS_TO_CANONICAL = new Map([
  ['dialog_enhancer', 'dialogenhancer'],
  ['remote', 'remote_boost'],
  ['textexpander', 'text_expander'],
  ['picasaviewer', 'picasa_viewer'],
  ['windowmanager', 'window_manager'],
  ['keyboardremapper', 'keyboard_remapper'],
  ['filelocksmith', 'file_locksmith'],
  ['quicklook', 'quick_look'],
]);

function readUtf8(relPath) {
  return fs.readFileSync(path.join(REPO_ROOT, relPath), 'utf8');
}

function main() {
  const errors = [];

  // 1. Extract canonical builtin IDs from MessageBridge.cpp::isCoreBuiltinPlugin
  const bridgeSrc = readUtf8('src/core/ipc/MessageBridge.cpp');
  const bridgeMatch = bridgeSrc.match(/bool\s+isCoreBuiltinPlugin\s*\([^)]*\)\s*\{([\s\S]*?)\}/);
  if (!bridgeMatch) {
    console.error('[ERROR] 未找到 MessageBridge.cpp::isCoreBuiltinPlugin 定义');
    process.exit(1);
  }
  const bridgeIds = new Set();
  for (const m of bridgeMatch[1].matchAll(/id\s*==\s*"([a-z0-9_]+)"/g)) {
    const raw = m[1];
    bridgeIds.add(ALIAS_TO_CANONICAL.get(raw) || raw);
  }

  // 2. Extract {builtinId, shortcode} from UpdateChecker.cpp::kBuiltinModuleSpecs
  //    and {featureKey, shortcode} from UpdateChecker.cpp::kWindowManagerSubmoduleSpecs
  const updaterCpp = readUtf8('src/core/update/UpdateChecker.cpp');
  const specsMatch = updaterCpp.match(/kBuiltinModuleSpecs\s*=\s*\{\{([\s\S]*?)\}\};/);
  if (!specsMatch) {
    console.error('[ERROR] 未找到 UpdateChecker.cpp::kBuiltinModuleSpecs 定义');
    process.exit(1);
  }
  const cppIds = new Set();
  const cppCodes = new Set();
  for (const m of specsMatch[1].matchAll(/\{\s*"([a-z0-9_]+)"\s*,\s*"([a-z0-9_]+)"\s*\}/g)) {
    cppIds.add(m[1]);
    cppCodes.add(m[2]);
  }

  const wmSpecsMatch = updaterCpp.match(/kWindowManagerSubmoduleSpecs\s*=\s*\{\{([\s\S]*?)\}\};/);
  if (!wmSpecsMatch) {
    console.error('[ERROR] 未找到 UpdateChecker.cpp::kWindowManagerSubmoduleSpecs 定义');
    process.exit(1);
  }
  const cppWmKeys = new Set();
  const cppWmCodes = new Set();
  for (const m of wmSpecsMatch[1].matchAll(/\{\s*"([a-zA-Z0-9_]+)"\s*,\s*"([a-z0-9_]+)"\s*\}/g)) {
    cppWmKeys.add(m[1]);
    cppWmCodes.add(m[2]);
    cppCodes.add(m[2]);
  }

  // 2.5 Extract WindowKit feature keys from WindowKitController.cpp::buildDefaultSettingsJson
  const wkSrc = readUtf8('src/core/ipc/WindowKitController.cpp');
  const wkFeatMatch = wkSrc.match(/buildDefaultSettingsJson\s*\([^)]*\)\s*\{[\s\S]*?\{"features",\s*\{([\s\S]*?)\}\}/);
  if (!wkFeatMatch) {
    console.error('[ERROR] 未找到 WindowKitController.cpp::buildDefaultSettingsJson 中的 features 清单');
    process.exit(1);
  }
  const wkFeatureKeys = new Set();
  for (const m of wkFeatMatch[1].matchAll(/\{\s*"([a-zA-Z0-9_]+)"\s*,/g)) {
    wkFeatureKeys.add(m[1]);
  }

  // The EisbarTools fork intentionally has no telemetry Worker. Keep validating
  // the local catalogs and require the sender to remain a no-op in that branch.
  const workerPath = path.join(REPO_ROOT, 'infra/update-worker/src/index.js');
  const workerSrc = fs.existsSync(workerPath) ? fs.readFileSync(workerPath, 'utf8') : null;
  const workerCodes = workerSrc === null ? null : new Set();
  if (workerSrc !== null) {
    const catalogMatch = workerSrc.match(/export\s+const\s+MODULE_CATALOG\s*=\s*Object\.freeze\(\{([\s\S]*?)\}\);/);
    if (!catalogMatch) {
      errors.push('未找到 infra/update-worker/src/index.js::MODULE_CATALOG 定义');
    } else {
      for (const m of catalogMatch[1].matchAll(/^\s*([a-z0-9_]+)\s*:\s*\{/gm)) workerCodes.add(m[1]);
    }
  } else {
    const sender = updaterCpp.match(/void\s+UpdateChecker::sendDecoupledMonthlyInsights\s*\([^)]*\)\s*\{([^}]+)\}/);
    const body = sender?.[1].replace(/\/\/[^\r\n]*|\/\*[\s\S]*?\*\//g, '').trim();
    if (body !== 'return;') errors.push('无遥测 Worker 的分支必须保持 sendDecoupledMonthlyInsights 为空操作');
  }

  // 4. Compare both local revision constants and the optional Worker revision.
  const updaterH = readUtf8('src/core/update/UpdateChecker.h');
  const cppRevMatch = updaterH.match(/BuiltinModuleCatalogRev\s*=\s*(\d+)/);
  const localRevs = [...updaterH.matchAll(/\b(?:kBuiltin|Builtin)ModuleCatalogRev\s*=\s*(\d+)/g)].map((m) => m[1]);
  if (localRevs.length !== 2 || new Set(localRevs).size !== 1) errors.push('本地目录修订号缺失或不一致');
  if (workerSrc !== null) {
    const workerRevMatch = workerSrc.match(/CURRENT_MODULE_CATALOG_REV\s*=\s*(\d+)/);
    if (!cppRevMatch || !workerRevMatch || cppRevMatch[1] !== workerRevMatch[1]) {
      errors.push('C++ 与 Worker 目录修订号缺失或不一致');
    }
  }

  // Check bridgeIds <-> cppIds
  for (const id of bridgeIds) {
    if (!cppIds.has(id)) {
      errors.push(`新增内置模块 "${id}" 尚未登记到 src/core/update/UpdateChecker.cpp::kBuiltinModuleSpecs`);
    }
  }
  for (const id of cppIds) {
    if (!bridgeIds.has(id)) {
      errors.push(`kBuiltinModuleSpecs 中的 "${id}" 未在 MessageBridge.cpp::isCoreBuiltinPlugin 中声明`);
    }
  }

  // Check wkFeatureKeys <-> cppWmKeys
  for (const fk of wkFeatureKeys) {
    if (!cppWmKeys.has(fk)) {
      errors.push(`新增窗口管理子功能 "${fk}" 尚未登记到 UpdateChecker.cpp::kWindowManagerSubmoduleSpecs`);
    }
  }
  for (const fk of cppWmKeys) {
    if (!wkFeatureKeys.has(fk)) {
      errors.push(`kWindowManagerSubmoduleSpecs 中的 "${fk}" 未在 WindowKitController.cpp::buildDefaultSettingsJson().features 中声明`);
    }
  }

  // Check cppCodes <-> workerCodes
  for (const code of workerCodes === null ? [] : cppCodes) {
    if (!workerCodes.has(code)) {
      errors.push(`C++ 模块短码 "${code}" 尚未登记到 infra/update-worker/src/index.js::MODULE_CATALOG`);
    }
  }
  for (const code of workerCodes || []) {
    if (!cppCodes.has(code)) {
      errors.push(`Worker MODULE_CATALOG 中的短码 "${code}" 在 C++ 模块目录中不存在`);
    }
  }

  if (errors.length > 0) {
    console.error('[ERROR] 内置模块脱钩统计目录三端一致性门禁未通过:');
    for (const err of errors) {
      console.error(`  - ${err}`);
    }
    process.exit(1);
  }

  console.log(
    `[OK] 内置模块目录一致门禁通过 (共 ${cppIds.size} 个核心模块 + ${cppWmCodes.size} 个窗口管理子模块 = ${cppCodes.size} 项, catalogRev=${cppRevMatch[1]}, telemetry=${workerSrc === null ? 'disabled' : 'worker'})`
  );
}

main();
