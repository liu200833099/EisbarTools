/* ─────────────────────────────────────────────────────────────────────────────
 * OmniBatteryFlyoutSection.tsx — BatteryHub-style Acrylic flyout summary section
 * ───────────────────────────────────────────────────────────────────────────── */

import { useCallback, useEffect, useState, type FC } from 'react';
import {
  BatteryMedium,
  Eye,
  EyeOff,
  Gamepad2,
  Headphones,
  Keyboard,
  Laptop,
  Monitor,
  Mouse,
  Zap,
} from 'lucide-react';
import { useTranslation } from 'react-i18next';
import { bridgeRequest, useBridgeEvent } from '../hooks/useBridge';
import { hasBatteryReading, type BatteryDeviceItem } from '../utils/batteryDevices';
import './OmniBatteryFlyoutSection.css';

interface OmniFlyoutSummary {
  batteryEnabled: boolean;
  systemAutoEnabled: boolean;
  perfEnabled: boolean;
  quickHideEnabled: boolean;
  batteries: BatteryDeviceItem[];
  perf?: {
    cpuPercent?: number;
    physicalPercent?: number;
    commitPercent?: number;
  };
  displaySnapshots?: {
    morningName: string;
    morningFile: string;
    morningReady: boolean;
    nightName: string;
    nightFile: string;
    nightReady: boolean;
  };
  quickHideActive?: boolean;
  quickHideHiddenCount?: number;
}

function SmallDevIcon({ type }: { type: string }) {
  switch (type) {
    case 'mouse': return <Mouse size={15} />;
    case 'keyboard': return <Keyboard size={15} />;
    case 'headset': return <Headphones size={15} />;
    case 'controller': return <Gamepad2 size={15} />;
    case 'laptop': return <Laptop size={15} />;
    default: return <BatteryMedium size={15} />;
  }
}

export const OmniBatteryFlyoutSection: FC<{ onResizeHint?: () => void }> = ({ onResizeHint }) => {
  const { t } = useTranslation();
  const [summary, setSummary] = useState<OmniFlyoutSummary | null>(null);

  const refresh = useCallback(() => {
    return bridgeRequest<OmniFlyoutSummary>('omni.flyout.getSummary', undefined, { silent: true })
      .then((res) => {
        if (!res) return;
        setSummary(res);
        onResizeHint?.();
      })
      .catch(() => { /* Ignore while preloading */ });
  }, [onResizeHint]);

  useEffect(() => {
    // TrayWindow drops events while hidden, so the cached list can miss USB hotplug or an enable change.
    const handleShow = () => { void refresh(); };
    window.addEventListener('tray:show', handleShow);
    void refresh();
    return () => window.removeEventListener('tray:show', handleShow);
  }, [refresh]);

  useBridgeEvent('omni.battery.updated', (raw) => {
    const ev = raw as { devices?: BatteryDeviceItem[] } | null;
    if (!Array.isArray(ev?.devices)) return;
    setSummary((prev) => (prev ? { ...prev, batteries: ev.devices! } : prev));
    onResizeHint?.();
  });

  useBridgeEvent('omni.perf.sample', (raw) => {
    const ev = raw as { cpuPercent?: number; physicalPercent?: number; commitPercent?: number } | null;
    if (!ev) return;
    setSummary((prev) => (prev ? { ...prev, perf: ev } : prev));
  });

  useBridgeEvent('omni.quickHide.changed', (raw) => {
    const ev = raw as { active?: boolean; hiddenCount?: number } | null;
    if (!ev) return;
    setSummary((prev) => (prev ? { ...prev, quickHideActive: ev.active, quickHideHiddenCount: ev.hiddenCount } : prev));
  });

  if (!summary) return null;
  const batteries = summary.batteryEnabled ? summary.batteries.filter(hasBatteryReading) : [];
  const hasBat = batteries.length > 0;
  const hasPerf = summary.perfEnabled && summary.perf && typeof summary.perf.physicalPercent === 'number';
  const hasQuickActions =
    (summary.systemAutoEnabled && (summary.displaySnapshots?.morningReady || summary.displaySnapshots?.nightReady)) ||
    summary.quickHideEnabled;

  if (!hasBat && !hasPerf && !hasQuickActions) return null;

  return (
    <div className="omni-flyout-box">
      {hasBat && (
        <div className="omni-flyout-bat-list">
          {batteries.map((d, idx) => {
            const pct = d.offline ? null : d.capacity;
            const tone = pct == null ? 'unknown' : d.charging || pct > 20 ? 'ok' : pct <= 10 ? 'bad' : 'warn';
            return (
              <div
                key={d.id}
                className={`omni-bat-row${d.offline ? ' off' : ''}`}
                data-tone={tone}
                style={{ animationDelay: `${Math.min(idx, 5) * 32 + 25}ms` }}
              >
                <div className="omni-bat-icon"><SmallDevIcon type={d.deviceType} /></div>
                <div className="omni-bat-body">
                  <div className="omni-bat-name">
                    <span title={d.name}>{d.name}</span>
                    {d.charging && !d.offline && <Zap size={12} className="omni-bat-bolt" />}
                  </div>
                  {pct != null && (
                    <div className="omni-bat-track">
                      <span className="omni-bat-fill" style={{ width: `${pct}%` }} />
                    </div>
                  )}
                </div>
                <div className="omni-bat-pct" style={{ minWidth: '4.6em', whiteSpace: 'nowrap' }}>
                  {pct != null ? `${d.estimated ? '≈' : ''}${pct}%` : t('omni.bhSleep')}
                </div>
              </div>
            );
          })}
        </div>
      )}

      {hasPerf && (
        <div className="omni-flyout-perf-strip">
          <span>MEM <strong>{summary.perf!.physicalPercent!.toFixed(0)}%</strong></span>
          <span>CMT <strong>{summary.perf!.commitPercent!.toFixed(0)}%</strong></span>
          <span>CPU <strong>{summary.perf!.cpuPercent!.toFixed(0)}%</strong></span>
        </div>
      )}

      {hasQuickActions && (
        <div className="omni-flyout-quick-row">
          {summary.systemAutoEnabled && summary.displaySnapshots?.morningReady && (
            <button
              type="button"
              className="omni-flyout-pill"
              onClick={() => void bridgeRequest('omni.systemAuto.applySnapshot', { snapshotFile: summary.displaySnapshots!.morningFile })}
            >
              <Monitor size={12} /> {summary.displaySnapshots.morningName}
            </button>
          )}
          {summary.systemAutoEnabled && summary.displaySnapshots?.nightReady && (
            <button
              type="button"
              className="omni-flyout-pill"
              onClick={() => void bridgeRequest('omni.systemAuto.applySnapshot', { snapshotFile: summary.displaySnapshots!.nightFile })}
            >
              <Monitor size={12} /> {summary.displaySnapshots.nightName}
            </button>
          )}
          {summary.quickHideEnabled && (
            <button
              type="button"
              className="omni-flyout-pill"
              onClick={async () => {
                await bridgeRequest(summary.quickHideActive ? 'omni.quickHide.restoreNow' : 'omni.quickHide.hideNow');
                void refresh();
              }}
            >
              {summary.quickHideActive ? <Eye size={12} /> : <EyeOff size={12} />}
              {summary.quickHideActive
                ? t('omni.flyoutRestore', { count: summary.quickHideHiddenCount ?? 0 })
                : 'QuickHide'}
            </button>
          )}
        </div>
      )}
    </div>
  );
};
