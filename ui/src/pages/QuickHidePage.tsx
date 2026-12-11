/* ─────────────────────────────────────────────────────────────────────────────
 * QuickHidePage.tsx — QuickHide boss-key window/process hiding, context menu,
 *                     WASAPI mute/suspend & proportional scaling
 * ───────────────────────────────────────────────────────────────────────────── */

import { useCallback, useEffect, useState, type FC, type MouseEvent } from 'react';
import {
  AppWindow,
  Download,
  Eye,
  EyeOff,
  Layers,
  Minimize2,
  Plus,
  RefreshCw,
  Star,
  Trash2,
} from 'lucide-react';
import { toast } from 'sonner';
import { useTranslation } from 'react-i18next';
import {
  Button,
  Card,
  DisabledCascade,
  NumberInput,
  PageSkeleton,
  SettingGroup,
  SettingRow,
  Toggle,
} from '../components/UIKit';
import { HotkeyRecorder } from '../components/HotkeyRecorder';
import { bridgeRequest, useBridgeEvent } from '../hooks/useBridge';

interface QuickHideState {
  enabled: boolean;
  active: boolean;
  hiddenCount: number;
  listMode: 'process' | 'window';
  showBackgroundProcs: boolean;
  hideTaskbarWhenScaled: boolean;
  processes: string[];
  processKeywords: string[];
  processExclusions: string[];
  extraClasses: string[];
  scale: Record<string, number>;
  hideHotkey: string;
  showHotkey: string;
  scaleHotkey: string;
  muteOnHide: boolean;
  suspendOnHide: boolean;
  restoreOnExit: boolean;
  watchIntervalMs: number;
  importedFrom?: string;
}

interface RunningProc {
  normName: string;
  displayName: string;
  windowTitle: string;
  exePath: string;
  windowCount: number;
  scalePercent: number;
  isDefault: boolean;
  matchedByKeyword: boolean;
  hidden: boolean;
  checked: boolean;
}

interface RunningWin {
  hwnd: string;
  pid: number;
  normName: string;
  displayName: string;
  windowTitle: string;
  exePath: string;
  scalePercent: number;
  isDefault: boolean;
  hidden: boolean;
  checked: boolean;
}

interface ContextMenuState {
  x: number;
  y: number;
  hwnd?: string;
  normName: string;
  displayName: string;
  isDefault: boolean;
  hidden: boolean;
  scalePercent: number;
}

interface ScaleModalState {
  hwnd?: string;
  normName: string;
  displayName: string;
  percent: number;
}

export const QuickHidePage: FC = () => {
  const { t } = useTranslation();
  const [state, setState] = useState<QuickHideState | null>(null);
  const [procs, setProcs] = useState<RunningProc[]>([]);
  const [windows, setWindows] = useState<RunningWin[]>([]);
  const [newProc, setNewProc] = useState('');
  const [newKw, setNewKw] = useState('');
  const [ctxMenu, setCtxMenu] = useState<ContextMenuState | null>(null);
  const [scaleModal, setScaleModal] = useState<ScaleModalState | null>(null);

  const loadState = useCallback(async () => {
    const st = await bridgeRequest<QuickHideState>('omni.quickHide.getState', undefined, { silent: true });
    if (!st) return;
    setState(st);
    if (st.listMode === 'window') {
      const wRes = await bridgeRequest<{ items?: RunningWin[] }>('omni.quickHide.listWindows', undefined, { silent: true });
      if (Array.isArray(wRes?.items)) setWindows(wRes.items);
    } else {
      const pRes = await bridgeRequest<{ items?: RunningProc[] }>('omni.quickHide.listProcesses', undefined, { silent: true });
      if (Array.isArray(pRes?.items)) setProcs(pRes.items);
    }
  }, []);

  useEffect(() => {
    void loadState();
  }, [loadState]);

  useEffect(() => {
    if (!ctxMenu) return;
    const close = () => setCtxMenu(null);
    window.addEventListener('click', close);
    window.addEventListener('scroll', close, true);
    return () => {
      window.removeEventListener('click', close);
      window.removeEventListener('scroll', close, true);
    };
  }, [ctxMenu]);

  useBridgeEvent('omni.quickHide.changed', (raw) => {
    const ev = raw as { active?: boolean; hiddenCount?: number } | null;
    if (!ev) return;
    setState((prev) => (prev ? { ...prev, active: Boolean(ev.active), hiddenCount: ev.hiddenCount ?? 0 } : prev));
    void loadState();
  });

  if (!state) return <PageSkeleton />;

  const patch = async (partial: Partial<QuickHideState>) => {
    setState((prev) => (prev ? { ...prev, ...partial } : prev));
    await bridgeRequest('omni.quickHide.setSettings', partial);
  };

  // 进程模式勾选：严格遵循原版逻辑——保留未运行的已配置进程，关键词命中项取消勾选进排除名单
  const toggleProcessRow = async (row: RunningProc) => {
    const nextChecked = !row.checked;
    let nextProcs = [...state.processes];
    let nextExcl = state.processExclusions.filter((x) => x.toLowerCase() !== row.normName);

    if (nextChecked) {
      if (!nextProcs.includes(row.normName)) {
        nextProcs = [...nextProcs, row.normName];
      }
    } else {
      nextProcs = nextProcs.filter((x) => x.toLowerCase() !== row.normName);
      if (row.matchedByKeyword) {
        nextExcl = [...nextExcl, row.normName];
      }
    }
    await patch({ processes: nextProcs, processExclusions: nextExcl });
    await loadState();
  };

  // 窗口模式勾选：独立句柄勾选与 opt-out（不误伤同进程其他窗口）
  const toggleWindowRow = async (row: RunningWin) => {
    const nextChecked = !row.checked;
    setWindows((prev) => prev.map((w) => (w.hwnd === row.hwnd ? { ...w, checked: nextChecked } : w)));
    await bridgeRequest('omni.quickHide.toggleWindowCheck', { hwnd: row.hwnd, checked: nextChecked });
  };

  const openContextMenu = (e: MouseEvent, item: Omit<ContextMenuState, 'x' | 'y'>) => {
    e.preventDefault();
    e.stopPropagation();
    const menuW = 210;
    const menuH = 160;
    const x = Math.min(e.clientX, window.innerWidth - menuW - 8);
    const y = Math.min(e.clientY, window.innerHeight - menuH - 8);
    setCtxMenu({ x: Math.max(8, x), y: Math.max(8, y), ...item });
  };

  const handleAddDefault = async (normName: string) => {
    setCtxMenu(null);
    const res = await bridgeRequest<{ success?: boolean }>('omni.quickHide.addDefaultProcess', { procName: normName });
    if (res?.success) {
      toast.success(t('omni.qhAddedDefault', 'Added to default hidden processes'));
      await loadState();
    }
  };

  const handleRemoveDefault = async (normName: string) => {
    setCtxMenu(null);
    const res = await bridgeRequest<{ success?: boolean }>('omni.quickHide.removeDefaultProcess', { procName: normName });
    if (res?.success) {
      toast.info(t('omni.qhRemovedDefault', 'Removed from default hidden processes'));
      await loadState();
    }
  };

  const handleSingleHide = async (target: { hwnd?: string; normName: string }) => {
    setCtxMenu(null);
    const res = await bridgeRequest<{ count?: number }>('omni.quickHide.hideSingle', {
      hwnd: target.hwnd ?? '',
      procName: target.normName,
    });
    toast.info(t('omni.qhHidden', { count: res?.count ?? 0 }));
    await loadState();
  };

  const handleSingleRestore = async (target: { hwnd?: string; normName: string }) => {
    setCtxMenu(null);
    const res = await bridgeRequest<{ count?: number }>('omni.quickHide.restoreSingle', {
      hwnd: target.hwnd ?? '',
      procName: target.normName,
    });
    toast.success(t('omni.qhRestored', { count: res?.count ?? 0 }));
    await loadState();
  };

  const handleApplyScaleModal = async () => {
    if (!scaleModal) return;
    const pct = Math.max(25, Math.min(100, scaleModal.percent));
    const res = await bridgeRequest<{ count?: number }>('omni.quickHide.scaleSingle', {
      hwnd: scaleModal.hwnd ?? '',
      procName: scaleModal.normName,
      percent: pct,
    });
    toast.success(t('omni.qhScaled', { count: res?.count ?? 0 }));
    setScaleModal(null);
    await loadState();
  };

  const addManualProc = async () => {
    const clean = newProc.trim().toLowerCase().replace(/\.exe$/i, '');
    if (!clean) return;
    await handleAddDefault(clean);
    setNewProc('');
  };

  const addKeyword = async () => {
    const clean = newKw.trim().toLowerCase();
    if (!clean) return;
    if (!state.processKeywords.includes(clean)) {
      await patch({ processKeywords: [...state.processKeywords, clean] });
      await loadState();
    }
    setNewKw('');
  };

  const removeKeyword = async (kw: string) => {
    await patch({ processKeywords: state.processKeywords.filter((x) => x !== kw) });
    await loadState();
  };

  const switchListMode = async (mode: 'process' | 'window') => {
    if (state.listMode === mode) return;
    await patch({ listMode: mode });
    await loadState();
  };

  return (
    <div style={{ display: 'flex', flexDirection: 'column', gap: 16 }}>
      <Card>
        <SettingRow
          label={t('omni.qhEnableLabel', 'Enable QuickHide Boss-Key Engine')}
          description={t('omni.qhEnableDesc', 'Supports process & per-window modes, right-click default rules, WASAPI mute/suspend & proportional scaling.')}
        >
          <Toggle id="omni-qh-enabled" checked={state.enabled} onChange={(v) => void patch({ enabled: v }).then(() => void loadState())} />
        </SettingRow>
      </Card>

      <DisabledCascade disabled={!state.enabled}>
        {!state.hideHotkey && !state.showHotkey && !state.scaleHotkey && (
          <Card>
            <div style={{ fontSize: 13, color: 'var(--text-primary)', fontWeight: 600 }}>
              {t('omni.qhNoHotkeyHint', 'No QuickHide hotkeys configured yet. Record your preferred hide/restore shortcuts below.')}
            </div>
          </Card>
        )}

        <SettingGroup title={t('omni.qhStatusGroup', 'Live Controls')}>
          <Card>
            <div style={{ display: 'flex', alignItems: 'center', justifyContent: 'space-between', flexWrap: 'wrap', gap: 10 }}>
              <div style={{ display: 'flex', flexDirection: 'column', gap: 2 }}>
                <span style={{ fontSize: 13, color: 'var(--text-secondary)' }}>
                  <strong>
                    {state.active
                      ? t('omni.qhStateActive', { count: state.hiddenCount })
                      : t('omni.qhStateIdle', 'Visible')}
                  </strong>
                </span>
                {state.importedFrom && (
                  <span style={{ fontSize: 12, color: 'var(--text-muted)' }}>
                    {t('omni.qhImportedTag', 'Migrated from legacy quickHide.ini')}
                  </span>
                )}
              </div>
              <div style={{ display: 'flex', gap: 8, flexWrap: 'wrap' }}>
                <Button
                  variant="secondary"
                  onClick={async () => {
                    const r = await bridgeRequest<{ success?: boolean }>('omni.quickHide.importLegacyIni');
                    if (r?.success) {
                      toast.success(t('omni.qhImportOk', 'Imported target processes and hotkeys from quickHide.ini'));
                      await loadState();
                    } else {
                      toast.error(t('omni.qhImportNotFound', 'quickHide.ini not found'));
                    }
                  }}
                >
                  <Download size={14} /> {t('omni.qhImportBtn', 'Import quickHide.ini')}
                </Button>
                <Button
                  variant="primary"
                  onClick={async () => {
                    const r = await bridgeRequest<{ count?: number }>('omni.quickHide.hideNow');
                    toast.info(t('omni.qhHidden', { count: r?.count ?? 0 }));
                    await loadState();
                  }}
                >
                  <EyeOff size={14} /> {t('omni.qhHideBtn', 'Hide Now')}
                </Button>
                <Button
                  variant="secondary"
                  onClick={async () => {
                    const r = await bridgeRequest<{ count?: number }>('omni.quickHide.restoreNow');
                    toast.success(t('omni.qhRestored', { count: r?.count ?? 0 }));
                    await loadState();
                  }}
                >
                  <Eye size={14} /> {t('omni.qhRestoreBtn', 'Restore All')}
                </Button>
                <Button
                  variant="secondary"
                  onClick={async () => {
                    const r = await bridgeRequest<{ count?: number }>('omni.quickHide.scaleNow');
                    toast.info(t('omni.qhScaled', { count: r?.count ?? 0 }));
                  }}
                >
                  <Minimize2 size={14} /> {t('omni.qhScaleBtn', 'Scale Windows')}
                </Button>
              </div>
            </div>
          </Card>
        </SettingGroup>

        {/* 核心四列目标列表（进程模式 / 窗口模式 + 右键菜单 + 双击缩放） */}
        <SettingGroup title={t('omni.qhTargetsGroup', 'Target Processes & Windows')}>
          <Card>
            <div style={{ display: 'flex', alignItems: 'center', justifyContent: 'space-between', flexWrap: 'wrap', gap: 10, marginBottom: 12 }}>
              <div style={{ display: 'flex', gap: 6 }}>
                <Button
                  variant={state.listMode === 'process' ? 'primary' : 'secondary'}
                  onClick={() => void switchListMode('process')}
                >
                  <Layers size={14} /> {t('omni.qhModeProcess', 'Process Mode')}
                </Button>
                <Button
                  variant={state.listMode === 'window' ? 'primary' : 'secondary'}
                  onClick={() => void switchListMode('window')}
                >
                  <AppWindow size={14} /> {t('omni.qhModeWindow', 'Window Mode')}
                </Button>
              </div>
              <div style={{ display: 'flex', alignItems: 'center', gap: 12 }}>
                {state.listMode === 'process' && (
                  <label style={{ display: 'inline-flex', alignItems: 'center', gap: 6, fontSize: 12.5, color: 'var(--text-secondary)', cursor: 'pointer' }}>
                    <input
                      type="checkbox"
                      checked={state.showBackgroundProcs}
                      onChange={(e) => void patch({ showBackgroundProcs: e.target.checked }).then(() => void loadState())}
                    />
                    <span>{t('omni.qhShowBgProcs', 'Show background processes')}</span>
                  </label>
                )}
                <Button variant="secondary" onClick={() => void loadState()}>
                  <RefreshCw size={14} /> {t('omni.qhRefreshBtn', 'Refresh')}
                </Button>
              </div>
            </div>

            <div style={{ fontSize: 12, color: 'var(--text-muted)', marginBottom: 10 }}>
              {state.listMode === 'window'
                ? t('omni.qhWindowModeTip', 'Window mode: check specific windows independently (e.g. hide only one browser window). Right-click to add to default processes or scale.')
                : t('omni.qhProcessModeTip', 'Process mode: check to auto-save immediately. Right-click any row to add/remove default hidden process or set scale ratio; double-click to scale.')}
            </div>

            {/* 四列表头：软件名称 | 窗口标题 | 软件地址 | 大小% */}
            <div style={{ border: '1px solid var(--border-subtle)', borderRadius: 8, overflow: 'hidden' }}>
              <div
                style={{
                  display: 'grid',
                  gridTemplateColumns: '1.25fr 1.6fr 1.4fr 68px',
                  gap: 8,
                  padding: '8px 10px',
                  background: 'var(--bg-secondary)',
                  borderBottom: '1px solid var(--border-subtle)',
                  fontSize: 12,
                  fontWeight: 600,
                  color: 'var(--text-secondary)',
                }}
              >
                <span>{t('omni.qhColApp', 'Application')}</span>
                <span>{t('omni.qhColTitle', 'Window Title')}</span>
                <span>{t('omni.qhColPath', 'Executable Path')}</span>
                <span style={{ textAlign: 'right' }}>{t('omni.qhColScale', 'Scale %')}</span>
              </div>

              <div style={{ maxHeight: 280, overflowY: 'auto' }}>
                {state.listMode === 'process' ? (
                  procs.length === 0 ? (
                    <div style={{ padding: 24, textAlign: 'center', fontSize: 12.5, color: 'var(--text-muted)' }}>
                      {t('omni.qhListEmpty', 'No running desktop apps detected. Click Refresh after launching target apps.')}
                    </div>
                  ) : (
                    procs.map((p) => (
                      <div
                        key={p.normName}
                        onContextMenu={(e) => openContextMenu(e, {
                          normName: p.normName,
                          displayName: p.displayName,
                          isDefault: p.isDefault,
                          hidden: p.hidden,
                          scalePercent: p.scalePercent,
                        })}
                        onDoubleClick={() => setScaleModal({
                          normName: p.normName,
                          displayName: p.displayName,
                          percent: p.scalePercent,
                        })}
                        style={{
                          display: 'grid',
                          gridTemplateColumns: '1.25fr 1.6fr 1.4fr 68px',
                          gap: 8,
                          alignItems: 'center',
                          padding: '7px 10px',
                          borderBottom: '1px solid var(--border-subtle)',
                          fontSize: 12.5,
                          cursor: 'default',
                          background: p.hidden ? 'var(--bg-secondary)' : 'transparent',
                        }}
                      >
                        <label style={{ display: 'flex', alignItems: 'center', gap: 7, minWidth: 0, cursor: 'pointer' }}>
                          <input type="checkbox" checked={p.checked} onChange={() => void toggleProcessRow(p)} />
                          <span style={{ overflow: 'hidden', textOverflow: 'ellipsis', whiteSpace: 'nowrap', fontWeight: p.isDefault ? 600 : 500 }}>
                            {p.displayName}
                          </span>
                          {p.isDefault && <Star size={11} style={{ color: '#f5a93a', flexShrink: 0 }} />}
                          {p.hidden && (
                            <span style={{ fontSize: 12, color: '#38bdf8', flexShrink: 0 }}>
                              [{t('omni.qhHiddenBadge', 'Hidden')}]
                            </span>
                          )}
                        </label>
                        <span style={{ overflow: 'hidden', textOverflow: 'ellipsis', whiteSpace: 'nowrap', color: 'var(--text-secondary)' }} title={p.windowTitle}>
                          {p.windowTitle || '-'}
                        </span>
                        <span style={{ overflow: 'hidden', textOverflow: 'ellipsis', whiteSpace: 'nowrap', color: 'var(--text-muted)', fontSize: 12 }} title={p.exePath}>
                          {p.exePath || '-'}
                        </span>
                        <span style={{ textAlign: 'right', fontFamily: 'var(--font-mono)', color: p.scalePercent < 100 ? '#38bdf8' : 'var(--text-secondary)' }}>
                          {p.scalePercent}%
                        </span>
                      </div>
                    ))
                  )
                ) : (
                  windows.length === 0 ? (
                    <div style={{ padding: 24, textAlign: 'center', fontSize: 12.5, color: 'var(--text-muted)' }}>
                      {t('omni.qhListEmpty', 'No running desktop apps detected. Click Refresh after launching target apps.')}
                    </div>
                  ) : (
                    windows.map((w) => (
                      <div
                        key={w.hwnd}
                        onContextMenu={(e) => openContextMenu(e, {
                          hwnd: w.hwnd,
                          normName: w.normName,
                          displayName: w.displayName,
                          isDefault: w.isDefault,
                          hidden: w.hidden,
                          scalePercent: w.scalePercent,
                        })}
                        onDoubleClick={() => setScaleModal({
                          hwnd: w.hwnd,
                          normName: w.normName,
                          displayName: w.windowTitle || w.displayName,
                          percent: w.scalePercent,
                        })}
                        style={{
                          display: 'grid',
                          gridTemplateColumns: '1.25fr 1.6fr 1.4fr 68px',
                          gap: 8,
                          alignItems: 'center',
                          padding: '7px 10px',
                          borderBottom: '1px solid var(--border-subtle)',
                          fontSize: 12.5,
                          cursor: 'default',
                          background: w.hidden ? 'var(--bg-secondary)' : 'transparent',
                        }}
                      >
                        <label style={{ display: 'flex', alignItems: 'center', gap: 7, minWidth: 0, cursor: 'pointer' }}>
                          <input type="checkbox" checked={w.checked} onChange={() => void toggleWindowRow(w)} />
                          <span style={{ overflow: 'hidden', textOverflow: 'ellipsis', whiteSpace: 'nowrap', fontWeight: w.isDefault ? 600 : 500 }}>
                            {w.displayName}
                          </span>
                          {w.isDefault && <Star size={11} style={{ color: '#f5a93a', flexShrink: 0 }} />}
                          {w.hidden && (
                            <span style={{ fontSize: 12, color: '#38bdf8', flexShrink: 0 }}>
                              [{t('omni.qhHiddenBadge', 'Hidden')}]
                            </span>
                          )}
                        </label>
                        <span style={{ overflow: 'hidden', textOverflow: 'ellipsis', whiteSpace: 'nowrap', color: 'var(--text-secondary)' }} title={w.windowTitle}>
                          {w.windowTitle || '-'}
                        </span>
                        <span style={{ overflow: 'hidden', textOverflow: 'ellipsis', whiteSpace: 'nowrap', color: 'var(--text-muted)', fontSize: 12 }} title={w.exePath}>
                          {w.exePath || '-'}
                        </span>
                        <span style={{ textAlign: 'right', fontFamily: 'var(--font-mono)', color: w.scalePercent < 100 ? '#38bdf8' : 'var(--text-secondary)' }}>
                          {w.scalePercent}%
                        </span>
                      </div>
                    ))
                  )
                )}
              </div>
            </div>

            {/* 默认隐藏进程标签（包含当前未运行的已配置进程如 DNF，确保永不丢失） */}
            <div style={{ marginTop: 14 }}>
              <div style={{ fontSize: 12.5, fontWeight: 600, color: 'var(--text-secondary)', marginBottom: 8 }}>
                {t('omni.qhDefaultProcsTitle', 'Default Hidden Processes')} ({state.processes.length})
              </div>
              {state.processes.length > 0 && (
                <div style={{ display: 'flex', flexWrap: 'wrap', gap: 8, marginBottom: 10 }}>
                  {state.processes.map((proc) => (
                    <div
                      key={proc}
                      style={{
                        display: 'inline-flex',
                        alignItems: 'center',
                        gap: 6,
                        padding: '4px 10px',
                        borderRadius: 999,
                        background: 'var(--bg-secondary)',
                        border: '1px solid var(--border-subtle)',
                        fontSize: 12.5,
                      }}
                    >
                      <span>{proc}</span>
                      {(state.scale[proc] ?? 100) < 100 && (
                        <span style={{ fontSize: 12, color: '#38bdf8', fontFamily: 'var(--font-mono)' }}>
                          {state.scale[proc]}%
                        </span>
                      )}
                      <button
                        type="button"
                        onClick={() => void handleRemoveDefault(proc)}
                        style={{ border: 0, background: 'transparent', color: 'var(--text-muted)', cursor: 'pointer', display: 'flex' }}
                      >
                        <Trash2 size={12} />
                      </button>
                    </div>
                  ))}
                </div>
              )}

              <div style={{ display: 'flex', gap: 8, flexWrap: 'wrap' }}>
                <input
                  type="text"
                  placeholder={t('omni.qhProcPlaceholder', 'Process name (e.g. dnf, douyin)')}
                  value={newProc}
                  onChange={(e) => setNewProc(e.target.value)}
                  onKeyDown={(e) => { if (e.key === 'Enter') void addManualProc(); }}
                  style={{ flex: 1, minWidth: 180, padding: '6px 10px', borderRadius: 6, border: '1px solid var(--border-subtle)', background: 'var(--bg-secondary)', color: 'var(--text-primary)', fontSize: 12.5 }}
                />
                <Button variant="secondary" onClick={() => void addManualProc()}><Plus size={14} /> {t('omni.qhAddProcBtn', 'Add Process')}</Button>
              </div>
            </div>

            {/* 模糊匹配关键词 */}
            <div style={{ marginTop: 12 }}>
              {state.processKeywords.length > 0 && (
                <div style={{ display: 'flex', flexWrap: 'wrap', gap: 6, marginBottom: 8 }}>
                  {state.processKeywords.map((kw) => (
                    <span
                      key={kw}
                      style={{
                        display: 'inline-flex',
                        alignItems: 'center',
                        gap: 6,
                        padding: '3px 9px',
                        borderRadius: 999,
                        background: 'var(--bg-secondary)',
                        border: '1px solid var(--border-subtle)',
                        fontSize: 12,
                      }}
                    >
                      <span>*{kw}*</span>
                      <button
                        type="button"
                        onClick={() => void removeKeyword(kw)}
                        style={{ border: 0, background: 'transparent', color: 'var(--text-muted)', cursor: 'pointer', display: 'flex' }}
                      >
                        <Trash2 size={11} />
                      </button>
                    </span>
                  ))}
                </div>
              )}
              <div style={{ display: 'flex', gap: 8 }}>
                <input
                  type="text"
                  placeholder={t('omni.qhKwPlaceholder', 'Add process keyword (fuzzy match)')}
                  value={newKw}
                  onChange={(e) => setNewKw(e.target.value)}
                  onKeyDown={(e) => { if (e.key === 'Enter') void addKeyword(); }}
                  style={{ flex: 1, padding: '5px 10px', borderRadius: 6, border: '1px solid var(--border-subtle)', background: 'var(--bg-secondary)', color: 'var(--text-primary)', fontSize: 12.5 }}
                />
                <Button variant="secondary" onClick={() => void addKeyword()}>{t('omni.qhAddKwBtn', 'Add Keyword')}</Button>
              </div>
            </div>
          </Card>
        </SettingGroup>

        <SettingGroup title={t('omni.qhHotkeysGroup', 'Hotkeys & Audio Policy')}>
          <Card>
            <SettingRow label={t('omni.qhHkHide', 'Hide hotkey')}>
              <HotkeyRecorder id="omni-qh-hk-hide" value={state.hideHotkey} onChange={(v) => void patch({ hideHotkey: v })} />
            </SettingRow>
            <SettingRow label={t('omni.qhHkShow', 'Restore hotkey')}>
              <HotkeyRecorder id="omni-qh-hk-show" value={state.showHotkey} onChange={(v) => void patch({ showHotkey: v })} />
            </SettingRow>
            <SettingRow label={t('omni.qhHkScale', 'Scale hotkey')}>
              <HotkeyRecorder id="omni-qh-hk-scale" value={state.scaleHotkey} onChange={(v) => void patch({ scaleHotkey: v })} />
            </SettingRow>
            <SettingRow
              label={t('omni.qhMuteLabel', 'Auto-mute target process on hide (WASAPI)')}
              description={t('omni.qhMuteDesc', 'Restores original mute state when windows are shown again.')}
            >
              <Toggle
                id="omni-qh-mute"
                checked={state.muteOnHide}
                onChange={(v) => void patch({ muteOnHide: v, suspendOnHide: v ? false : state.suspendOnHide })}
              />
            </SettingRow>
            <SettingRow
              label={t('omni.qhSuspendLabel', 'Suspend target process on hide (exclusive with mute)')}
              description={t('omni.qhSuspendDesc', 'Freezes audio and video streams via NtSuspendProcess and resumes on restore.')}
            >
              <Toggle
                id="omni-qh-suspend"
                checked={state.suspendOnHide}
                onChange={(v) => void patch({ suspendOnHide: v, muteOnHide: v ? false : state.muteOnHide })}
              />
            </SettingRow>
            <SettingRow label={t('omni.qhHideTaskbarScaled', 'Hide taskbar button while window is scaled down')}>
              <Toggle
                id="omni-qh-hide-tb"
                checked={state.hideTaskbarWhenScaled}
                onChange={(v) => void patch({ hideTaskbarWhenScaled: v })}
              />
            </SettingRow>
            <SettingRow label={t('omni.qhRestoreOnExit', 'Auto-restore hidden windows on exit')}>
              <Toggle id="omni-qh-restore-exit" checked={state.restoreOnExit} onChange={(v) => void patch({ restoreOnExit: v })} />
            </SettingRow>
            <SettingRow label={t('omni.qhWatchMs', 'Background watch interval (ms)')}>
              <NumberInput value={state.watchIntervalMs} min={150} max={3000} onChange={(v) => void patch({ watchIntervalMs: v })} />
            </SettingRow>
          </Card>
        </SettingGroup>
      </DisabledCascade>

      {/* 右键上下文菜单（完整复刻原版 quickHide 精髓） */}
      {ctxMenu && (
        <div
          onClick={(e) => e.stopPropagation()}
          style={{
            position: 'fixed',
            left: ctxMenu.x,
            top: ctxMenu.y,
            zIndex: 9999,
            minWidth: 196,
            padding: 6,
            borderRadius: 10,
            background: 'var(--bg-primary)',
            border: '1px solid var(--border-subtle)',
            boxShadow: '0 10px 28px rgba(0, 0, 0, 0.35)',
            display: 'flex',
            flexDirection: 'column',
            gap: 2,
          }}
        >
          <button
            type="button"
            onClick={() => void (ctxMenu.isDefault ? handleRemoveDefault(ctxMenu.normName) : handleAddDefault(ctxMenu.normName))}
            style={{
              textAlign: 'left',
              padding: '7px 10px',
              border: 0,
              borderRadius: 6,
              background: 'transparent',
              color: 'var(--text-primary)',
              fontSize: 12.5,
              cursor: 'pointer',
            }}
          >
            {ctxMenu.isDefault
              ? t('omni.qhCtxRemoveDefault', 'Remove from Default Processes')
              : t('omni.qhCtxAddDefault', 'Add to Default Hidden Processes')}
          </button>
          <button
            type="button"
            onClick={() => {
              const target = ctxMenu;
              setCtxMenu(null);
              setScaleModal({
                hwnd: target.hwnd,
                normName: target.normName,
                displayName: target.displayName,
                percent: target.scalePercent,
              });
            }}
            style={{
              textAlign: 'left',
              padding: '7px 10px',
              border: 0,
              borderRadius: 6,
              background: 'transparent',
              color: 'var(--text-primary)',
              fontSize: 12.5,
              cursor: 'pointer',
            }}
          >
            {t('omni.qhCtxScale', 'Set Scale Ratio...')} ({ctxMenu.scalePercent}%)
          </button>
          <div style={{ height: 1, background: 'var(--border-subtle)', margin: '3px 4px' }} />
          {ctxMenu.hidden ? (
            <button
              type="button"
              onClick={() => void handleSingleRestore({ hwnd: ctxMenu.hwnd, normName: ctxMenu.normName })}
              style={{
                textAlign: 'left',
                padding: '7px 10px',
                border: 0,
                borderRadius: 6,
                background: 'transparent',
                color: '#38bdf8',
                fontSize: 12.5,
                cursor: 'pointer',
              }}
            >
              {t('omni.qhCtxRestoreNow', 'Restore This Item')}
            </button>
          ) : (
            <button
              type="button"
              onClick={() => void handleSingleHide({ hwnd: ctxMenu.hwnd, normName: ctxMenu.normName })}
              style={{
                textAlign: 'left',
                padding: '7px 10px',
                border: 0,
                borderRadius: 6,
                background: 'transparent',
                color: 'var(--text-primary)',
                fontSize: 12.5,
                cursor: 'pointer',
              }}
            >
              {t('omni.qhCtxHideNow', 'Hide This Item Now')}
            </button>
          )}
        </div>
      )}

      {/* 双击/右键缩放弹窗 */}
      {scaleModal && (
        <div
          onClick={() => setScaleModal(null)}
          style={{
            position: 'fixed',
            inset: 0,
            zIndex: 9998,
            background: 'rgba(0, 0, 0, 0.45)',
            display: 'flex',
            alignItems: 'center',
            justifyContent: 'center',
          }}
        >
          <div
            onClick={(e) => e.stopPropagation()}
            style={{
              width: 340,
              padding: 18,
              borderRadius: 12,
              background: 'var(--bg-primary)',
              border: '1px solid var(--border-subtle)',
              display: 'flex',
              flexDirection: 'column',
              gap: 14,
            }}
          >
            <div style={{ fontSize: 14, fontWeight: 600, color: 'var(--text-primary)' }}>
              {t('omni.qhScaleModalTitle', 'Window Scale Ratio')} · {scaleModal.displayName}
            </div>
            <div style={{ display: 'flex', alignItems: 'center', gap: 12 }}>
              <input
                type="range"
                min={25}
                max={100}
                step={5}
                value={scaleModal.percent}
                onChange={(e) => setScaleModal({ ...scaleModal, percent: Number(e.target.value) })}
                style={{ flex: 1 }}
              />
              <span style={{ width: 46, textAlign: 'right', fontFamily: 'var(--font-mono)', fontWeight: 700, fontSize: 14 }}>
                {scaleModal.percent}%
              </span>
            </div>
            <div style={{ display: 'flex', gap: 6, flexWrap: 'wrap' }}>
              {[30, 50, 75, 100].map((v) => (
                <Button key={v} variant={scaleModal.percent === v ? 'primary' : 'secondary'} onClick={() => setScaleModal({ ...scaleModal, percent: v })}>
                  {v}%
                </Button>
              ))}
            </div>
            <div style={{ display: 'flex', justifyContent: 'flex-end', gap: 8 }}>
              <Button variant="secondary" onClick={() => setScaleModal(null)}>{t('omni.qhCancelBtn', 'Cancel')}</Button>
              <Button variant="primary" onClick={() => void handleApplyScaleModal()}>{t('omni.qhApplyScaleBtn', 'Apply & Save')}</Button>
            </div>
          </div>
        </div>
      )}
    </div>
  );
};
