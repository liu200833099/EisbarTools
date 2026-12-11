/* ─────────────────────────────────────────────────────────────────────────────
 * PerfGuardPage.tsx — Commit-memory forensics & non-activating taskbar perf bar
 * ───────────────────────────────────────────────────────────────────────────── */

import { useCallback, useEffect, useState, type FC } from 'react';
import { Camera, FolderOpen, RotateCcw } from 'lucide-react';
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
import { bridgeRequest, useBridgeEvent } from '../hooks/useBridge';

interface PerfLatest {
  cpuPercent?: number;
  physicalPercent?: number;
  commitPercent?: number;
  processCount?: number;
  handleCount?: number;
}

interface TopProc {
  pid: number;
  name: string;
  commitMb: number;
  workingSetMb: number;
  handles: number;
}

interface PerfGuardState {
  enabled: boolean;
  showWidget: boolean;
  widgetLocked: boolean;
  dockMode: 'topRight' | 'custom';
  monitorIndex: number;
  sampleSeconds: number;
  snapshotPercent: number;
  alertPercent: number;
  historyKeepDays: number;
  perfDir: string;
  latest: PerfLatest;
}

export const PerfGuardPage: FC = () => {
  const { t } = useTranslation();
  const [state, setState] = useState<PerfGuardState | null>(null);
  const [topProcs, setTopProcs] = useState<TopProc[]>([]);
  const [capturing, setCapturing] = useState(false);

  const loadState = useCallback(async () => {
    const res = await bridgeRequest<PerfGuardState>('omni.perfGuard.getState', undefined, { silent: true });
    if (res) setState(res);
  }, []);

  useEffect(() => {
    void loadState();
  }, [loadState]);

  useBridgeEvent('omni.perf.sample', (raw) => {
    const sample = raw as PerfLatest | null;
    if (!sample) return;
    setState((prev) => (prev ? { ...prev, latest: { ...prev.latest, ...sample } } : prev));
  });

  if (!state) return <PageSkeleton />;

  const patch = async (partial: Partial<PerfGuardState>) => {
    setState((prev) => (prev ? { ...prev, ...partial } : prev));
    await bridgeRequest('omni.perfGuard.setSettings', partial);
  };

  const handleCaptureNow = async () => {
    setCapturing(true);
    try {
      const res = await bridgeRequest<{ success: boolean; topProcesses?: TopProc[] }>('omni.perfGuard.captureSnapshot');
      if (res?.success) {
        setTopProcs(res.topProcesses ?? []);
        toast.success(t('omni.perfCaptured'));
      }
    } finally {
      setCapturing(false);
    }
  };

  return (
    <div style={{ display: 'flex', flexDirection: 'column', gap: 16 }}>
      <Card>
        <SettingRow
          label={t('omni.pgEnableLabel', 'Enable System Performance Monitor & Commit Forensics')}
          description={t('omni.pgEnableDesc', 'Tracks physical RAM, commit memory & CPU; dumps Top processes on threshold with zero ReadProcessMemory.')}
        >
          <Toggle id="omni-pg-enabled" checked={state.enabled} onChange={(v) => void patch({ enabled: v })} />
        </SettingRow>
      </Card>

      <DisabledCascade disabled={!state.enabled}>
        <SettingGroup title={t('omni.pgLiveGroup', 'Live Metrics')}>
          <Card>
            <div style={{ display: 'grid', gridTemplateColumns: 'repeat(4, minmax(0, 1fr))', gap: 12, marginBottom: 14 }}>
              <div style={{ padding: 12, borderRadius: 10, background: 'var(--bg-secondary)', border: '1px solid var(--border-subtle)' }}>
                <div style={{ fontSize: 12, color: 'var(--text-muted)' }}>{t('omni.pgPhysMem', 'Physical RAM')}</div>
                <div style={{ fontSize: 22, fontWeight: 700, color: '#2fd5a0', marginTop: 4 }}>
                  {(state.latest.physicalPercent ?? 0).toFixed(1)}%
                </div>
              </div>
              <div style={{ padding: 12, borderRadius: 10, background: 'var(--bg-secondary)', border: '1px solid var(--border-subtle)' }}>
                <div style={{ fontSize: 12, color: 'var(--text-muted)' }}>{t('omni.pgCommitMem', 'Commit Memory')}</div>
                <div style={{ fontSize: 22, fontWeight: 700, color: (state.latest.commitPercent ?? 0) >= state.snapshotPercent ? '#f5a93a' : '#38bdf8', marginTop: 4 }}>
                  {(state.latest.commitPercent ?? 0).toFixed(1)}%
                </div>
              </div>
              <div style={{ padding: 12, borderRadius: 10, background: 'var(--bg-secondary)', border: '1px solid var(--border-subtle)' }}>
                <div style={{ fontSize: 12, color: 'var(--text-muted)' }}>{t('omni.pgCpu', 'CPU Usage')}</div>
                <div style={{ fontSize: 22, fontWeight: 700, marginTop: 4 }}>
                  {(state.latest.cpuPercent ?? 0).toFixed(1)}%
                </div>
              </div>
              <div style={{ padding: 12, borderRadius: 10, background: 'var(--bg-secondary)', border: '1px solid var(--border-subtle)' }}>
                <div style={{ fontSize: 12, color: 'var(--text-muted)' }}>{t('omni.pgProcHandles', 'Processes / Handles')}</div>
                <div style={{ fontSize: 18, fontWeight: 700, marginTop: 6 }}>
                  {state.latest.processCount ?? 0} / {state.latest.handleCount ?? 0}
                </div>
              </div>
            </div>
            <div style={{ display: 'flex', gap: 8 }}>
              <Button variant="primary" disabled={capturing} onClick={() => void handleCaptureNow()}>
                <Camera size={14} /> {capturing ? t('omni.pgCapturing', 'Capturing...') : t('omni.pgCaptureBtn', 'Capture Process Snapshot')}
              </Button>
              <Button variant="secondary" onClick={() => void bridgeRequest('omni.perfGuard.openDir')}>
                <FolderOpen size={14} /> {t('omni.pgOpenDirBtn', 'Open Logs Directory')}
              </Button>
            </div>
            {topProcs.length > 0 && (
              <div style={{ marginTop: 12, maxHeight: 200, overflow: 'auto', fontSize: 12, fontFamily: 'var(--font-mono)' }}>
                {topProcs.map((p) => (
                  <div key={p.pid} style={{ display: 'flex', justifyContent: 'space-between', padding: '4px 0', borderBottom: '1px solid var(--border-subtle)' }}>
                    <span>{p.name} (PID {p.pid})</span>
                    <span>Commit {p.commitMb} MB · WS {p.workingSetMb} MB · Handles {p.handles}</span>
                  </div>
                ))}
              </div>
            )}
          </Card>
        </SettingGroup>

        <SettingGroup title={t('omni.pgBarGroup', 'Desktop Status Widget & Thresholds')}>
          <Card>
            <SettingRow
              label={t('omni.pgShowWidget', 'Show performance stats on desktop top-right widget')}
              description={t('omni.pgShowWidgetDesc', 'Displays RAM, commit memory & CPU on the desktop top-right glass card beneath all application windows. Right-click widget to switch monitors.')}
            >
              <Toggle id="omni-pg-widget" checked={state.showWidget} onChange={(v) => void patch({ showWidget: v })} />
            </SettingRow>
            <SettingRow label={t('omni.pgLockPos', 'Lock widget position')}>
              <div style={{ display: 'flex', gap: 8, alignItems: 'center' }}>
                <Toggle id="omni-pg-lock" checked={state.widgetLocked} onChange={(v) => void patch({ widgetLocked: v })} />
                <Button variant="secondary" onClick={() => void bridgeRequest('omni.perfGuard.resetWidgetPos')}>
                  <RotateCcw size={13} /> {t('omni.pgResetPosBtn', 'Snap to Top-Right')}
                </Button>
              </div>
            </SettingRow>
            <SettingRow label={t('omni.pgSampleSec', 'Sampling interval (seconds)')}>
              <NumberInput value={state.sampleSeconds} min={2} max={60} onChange={(v) => void patch({ sampleSeconds: v })} />
            </SettingRow>
            <SettingRow label={t('omni.pgSnapPct', 'Auto process-snapshot threshold (Commit %)')}>
              <NumberInput value={state.snapshotPercent} min={40} max={98} onChange={(v) => void patch({ snapshotPercent: v })} />
            </SettingRow>
            <SettingRow label={t('omni.pgAlertPct', 'Critical tray alert threshold (Commit %)')}>
              <NumberInput value={state.alertPercent} min={50} max={99} onChange={(v) => void patch({ alertPercent: v })} />
            </SettingRow>
            <SettingRow label={t('omni.pgKeepDays', 'History retention (days)')}>
              <NumberInput value={state.historyKeepDays} min={1} max={90} onChange={(v) => void patch({ historyKeepDays: v })} />
            </SettingRow>
          </Card>
        </SettingGroup>
      </DisabledCascade>
    </div>
  );
};
