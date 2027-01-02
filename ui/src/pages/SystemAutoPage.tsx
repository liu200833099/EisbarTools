/* ─────────────────────────────────────────────────────────────────────────────
 * SystemAutoPage.tsx — Multi-monitor CCD scheduler & wired-drop WiFi failover
 * ───────────────────────────────────────────────────────────────────────────── */

import { type FC } from 'react';
import { Monitor, Play, Save, Wifi } from 'lucide-react';
import { toast } from 'sonner';
import { OmniLoadError } from '../components/OmniLoadError';
import { useOmniState } from '../hooks/useOmniState';
import { useTranslation } from 'react-i18next';
import {
  Button,
  Card,
  DisabledCascade,
  NumberInput,
  PageSkeleton,
  Select,
  SettingGroup,
  SettingRow,
  Toggle,
} from '../components/UIKit';
import { bridgeRequest } from '../hooks/useBridge';

interface DisplayRuleCfg {
  name: string;
  time: string;
  snapshotFile: string;
  hasSnapshot?: boolean;
  enabled: boolean;
  weekdays: number[];
}

interface SystemAutoState {
  enabled: boolean;
  currentLayout: string;
  wiredConnected: boolean;
  currentWifiSsid: string;
  morningRule: DisplayRuleCfg;
  nightRule: DisplayRuleCfg;
  network: {
    enabled: boolean;
    ssid: string;
    pollSeconds: number;
    watchNoInternet: boolean;
    failThreshold: number;
    pingHost: string;
    cooldownMinutes: number;
  };
  popup: {
    position: number;
    confirmSeconds: number;
    skipConfirm: boolean;
  };
}

const WEEKDAY_KEYS = [
  { d: 1, key: 'omni.wdMon', fb: 'Mo' },
  { d: 2, key: 'omni.wdTue', fb: 'Tu' },
  { d: 3, key: 'omni.wdWed', fb: 'We' },
  { d: 4, key: 'omni.wdThu', fb: 'Th' },
  { d: 5, key: 'omni.wdFri', fb: 'Fr' },
  { d: 6, key: 'omni.wdSat', fb: 'Sa' },
  { d: 0, key: 'omni.wdSun', fb: 'Su' },
];

export const SystemAutoPage: FC = () => {
  const { t } = useTranslation();
  const { state, setState, loadFailed, loadState } = useOmniState<SystemAutoState>('systemAuto');

  if (loadFailed) return <OmniLoadError retry={loadState} />;
  if (!state) return <PageSkeleton />;

  const savePatch = async (patch: Record<string, unknown>) => {
    // The bridge dispatches the success/failure notification for setSettings.
    try {
      await bridgeRequest('omni.systemAuto.setSettings', patch);
    } catch {
      // Recover the actual settings after a rejected write as well.
    }
    await loadState();
  };

  const handleSaveSnapshot = async (snapshotFile: string, name: string) => {
    const res = await bridgeRequest<{ success: boolean; error?: string }>('omni.systemAuto.saveSnapshot', { snapshotFile });
    if (res?.success) {
      toast.success(t('omni.snapshotSaved', { name }));
      await loadState();
    } else {
      toast.error(res?.error || t('omni.snapshotSaveFailed'));
    }
  };

  const handleApplySnapshot = async (snapshotFile: string, name: string) => {
    const res = await bridgeRequest<{ success: boolean; error?: string }>('omni.systemAuto.applySnapshot', { snapshotFile });
    if (res?.success) {
      toast.success(t('omni.snapshotApplied', { name }));
      await loadState();
    } else {
      toast.error(res?.error || t('omni.snapshotApplyFailed'));
    }
  };

  const renderRuleCard = (key: 'morningRule' | 'nightRule', rule: DisplayRuleCfg) => {
    const toggleDay = (d: number) => {
      const next = rule.weekdays.includes(d)
        ? rule.weekdays.filter((x) => x !== d)
        : [...rule.weekdays, d];
      void savePatch({ [key]: { ...rule, weekdays: next } });
    };
    const snapTag = rule.hasSnapshot ? t('omni.saHasSnap', 'Saved') : t('omni.saNoSnap', 'No Snapshot');
    return (
      <div key={key} style={{ marginBottom: 12 }}>
        <Card>
          <SettingRow
            label={`${rule.name} (${snapTag})`}
            description={t('omni.saRuleDesc', 'Uses Windows CCD API with automatic target-id LUID remapping after reboot.')}
          >
            <Toggle
              id={`omni-sa-rule-${key}`}
              checked={rule.enabled}
              onChange={(v) => void savePatch({ [key]: { ...rule, enabled: v } })}
            />
          </SettingRow>
          <div style={{ display: 'flex', flexWrap: 'wrap', gap: 12, alignItems: 'center', marginTop: 10 }}>
            <label style={{ fontSize: 13, display: 'flex', alignItems: 'center', gap: 6 }}>
              {t('omni.saTimeLabel', 'Time')}
              <input
                type="time"
                value={rule.time}
                onChange={(e) => void savePatch({ [key]: { ...rule, time: e.target.value } })}
                style={{ padding: '4px 8px', borderRadius: 6, border: '1px solid var(--border-subtle)', background: 'var(--bg-secondary)', color: 'var(--text-primary)' }}
              />
            </label>
            <div style={{ display: 'flex', gap: 4 }}>
              {WEEKDAY_KEYS.map((w) => {
                const on = rule.weekdays.includes(w.d);
                return (
                  <button
                    key={w.d}
                    type="button"
                    onClick={() => toggleDay(w.d)}
                    style={{
                      width: 28,
                      height: 28,
                      borderRadius: 6,
                      border: '1px solid var(--border-subtle)',
                      background: on ? 'var(--primary)' : 'var(--bg-secondary)',
                      color: on ? '#fff' : 'var(--text-secondary)',
                      cursor: 'pointer',
                      fontSize: 12,
                    }}
                  >
                    {t(w.key, w.fb)}
                  </button>
                );
              })}
            </div>
            <div style={{ marginLeft: 'auto', display: 'flex', gap: 8 }}>
              <Button variant="secondary" onClick={() => void handleSaveSnapshot(rule.snapshotFile, rule.name)}>
                <Save size={14} /> {t('omni.saSaveBtn', 'Save Current')}
              </Button>
              <Button
                variant="primary"
                disabled={!rule.hasSnapshot}
                onClick={() => void handleApplySnapshot(rule.snapshotFile, rule.name)}
              >
                <Play size={14} /> {t('omni.saApplyBtn', 'Switch Now')}
              </Button>
            </div>
          </div>
        </Card>
      </div>
    );
  };

  return (
    <div style={{ display: 'flex', flexDirection: 'column', gap: 16 }}>
      <Card>
        <SettingRow
          label={t('omni.saEnableLabel', 'Enable Display Scheduler & WiFi Failover')}
          description={t('omni.saEnableDesc', 'Scheduled CCD display layouts (8h catch-up) and automatic WiFi fallback when Ethernet drops.')}
        >
          <Toggle id="omni-sa-enabled" checked={state.enabled} onChange={(v) => void savePatch({ enabled: v })} />
        </SettingRow>
      </Card>

      <DisabledCascade disabled={!state.enabled}>
        <SettingGroup title={t('omni.saDisplayGroup', 'Multi-Monitor CCD Schedules')}>
          <div style={{ fontSize: 12.5, color: 'var(--text-secondary)', marginBottom: 8, display: 'flex', alignItems: 'center', gap: 6 }}>
            <Monitor size={14} /> {state.currentLayout}
          </div>
          {renderRuleCard('morningRule', state.morningRule)}
          {renderRuleCard('nightRule', state.nightRule)}
        </SettingGroup>

        <SettingGroup title={t('omni.saNetGroup', 'Wired Drop WiFi Failover')}>
          <Card>
            <div style={{ fontSize: 12.5, color: 'var(--text-secondary)', marginBottom: 10, display: 'flex', alignItems: 'center', gap: 6 }}>
              <Wifi size={14} />
              {t('omni.saNetStatus', {
                wired: state.wiredConnected ? t('omni.saConnected', 'Connected') : t('omni.saDisconnected', 'Disconnected'),
                wifi: state.currentWifiSsid || t('omni.saNotConnected', 'None'),
              })}
            </div>
            <SettingRow label={t('omni.saNetEnable', 'Auto-connect WiFi when Ethernet disconnects')}>
              <Toggle
                id="omni-sa-net-enabled"
                checked={state.network.enabled}
                onChange={(v) => void savePatch({ network: { ...state.network, enabled: v } })}
              />
            </SettingRow>
            <SettingRow label={t('omni.saSsidLabel', 'Target WiFi SSID')}>
              <input
                type="text"
                value={state.network.ssid}
                onChange={(e) => setState({ ...state, network: { ...state.network, ssid: e.target.value } })}
                onBlur={() => void savePatch({ network: state.network })}
                style={{ width: 180, padding: '5px 10px', borderRadius: 6, border: '1px solid var(--border-subtle)', background: 'var(--bg-secondary)', color: 'var(--text-primary)' }}
              />
            </SettingRow>
            <SettingRow label={t('omni.saWatchNoNet', 'Detect Ethernet up with no internet access')}>
              <Toggle
                id="omni-sa-watch-nonet"
                checked={state.network.watchNoInternet}
                onChange={(v) => void savePatch({ network: { ...state.network, watchNoInternet: v } })}
              />
            </SettingRow>
            <SettingRow label={t('omni.saPollSec', 'Poll interval (seconds)')}>
              <NumberInput
                value={state.network.pollSeconds}
                min={10}
                max={600}
                onChange={(v) => void savePatch({ network: { ...state.network, pollSeconds: v } })}
              />
            </SettingRow>
            <SettingRow label={t('omni.saFailThreshold', 'Consecutive ping failures before failover')}>
              <NumberInput
                value={state.network.failThreshold}
                min={1}
                max={10}
                onChange={(v) => void savePatch({ network: { ...state.network, failThreshold: v } })}
              />
            </SettingRow>
          </Card>
        </SettingGroup>

        <SettingGroup title={t('omni.saPopupGroup', 'Non-Activating Confirmation Popup')}>
          <Card>
            <SettingRow
              label={t('omni.saPopupPos', 'Popup placement')}
              description={t('omni.saPopupPosDesc', 'Uses WS_EX_NOACTIVATE so gaming, remote desktop, or typing focus is never interrupted.')}
            >
              <Select
                value={String(state.popup.position)}
                onChange={(v) => void savePatch({ popup: { ...state.popup, position: Number(v) } })}
                options={[
                  { value: '0', label: t('omni.saPosCenter', 'Screen Center Card') },
                  { value: '1', label: t('omni.saPosCorner', 'Bottom-Right Toast') },
                ]}
              />
            </SettingRow>
            <SettingRow label={t('omni.saConfirmSec', 'Countdown seconds')}>
              <NumberInput
                value={state.popup.confirmSeconds}
                min={2}
                max={30}
                onChange={(v) => void savePatch({ popup: { ...state.popup, confirmSeconds: v } })}
              />
            </SettingRow>
            <SettingRow label={t('omni.saSkipConfirm', 'Skip confirmation and execute immediately')}>
              <Toggle
                id="omni-sa-skip-confirm"
                checked={state.popup.skipConfirm}
                onChange={(v) => void savePatch({ popup: { ...state.popup, skipConfirm: v } })}
              />
            </SettingRow>
          </Card>
        </SettingGroup>
      </DisabledCascade>
    </div>
  );
};
