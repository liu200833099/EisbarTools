/* ─────────────────────────────────────────────────────────────────────────────
 * BatteryHubPage.tsx — Peripheral battery monitor & BatteryHub tray settings
 * ───────────────────────────────────────────────────────────────────────────── */

import { useCallback, useEffect, useState, type FC } from 'react';
import {
  BatteryMedium,
  Headphones,
  Keyboard,
  Laptop,
  Mouse,
  Gamepad2,
  RefreshCw,
  Search,
  Zap,
} from 'lucide-react';
import { toast } from 'sonner';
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
import { bridgeRequest, useBridgeEvent } from '../hooks/useBridge';
import { hasBatteryReading, type BatteryDeviceItem } from '../utils/batteryDevices';

export type { BatteryDeviceItem } from '../utils/batteryDevices';

interface BatteryHubState {
  enabled: boolean;
  dllReady: boolean;
  trayMode: 'perDevice' | 'list';
  showTrayIcons: boolean;
  showDesktopWidget: boolean;
  showDeviceType: boolean;
  includeLaptopBattery: boolean;
  includeBleGatt: boolean;
  pollSeconds: number;
  lowBatteryNotify: boolean;
  lowBatteryThreshold: number;
  devices: BatteryDeviceItem[];
}

interface HidInspectItem {
  vendorId: number;
  productId: number;
  productName: string;
  manufacturer: string;
  channels: Array<{ usage_page: number; usage: number; input_report_len: number; output_report_len: number }>;
}

const DEFAULT_STATE: BatteryHubState = {
  enabled: false,
  dllReady: true,
  trayMode: 'perDevice',
  showTrayIcons: false,
  showDesktopWidget: true,
  showDeviceType: true,
  includeLaptopBattery: true,
  includeBleGatt: true,
  pollSeconds: 30,
  lowBatteryNotify: true,
  lowBatteryThreshold: 20,
  devices: [],
};

function DeviceIcon({ type }: { type: string }) {
  switch (type) {
    case 'mouse': return <Mouse size={18} />;
    case 'keyboard': return <Keyboard size={18} />;
    case 'headset': return <Headphones size={18} />;
    case 'controller': return <Gamepad2 size={18} />;
    case 'laptop': return <Laptop size={18} />;
    default: return <BatteryMedium size={18} />;
  }
}

function toneColor(cap: number, charging: boolean, offline: boolean): string {
  if (offline) return 'var(--text-muted)';
  if (charging) return '#38bdf8';
  if (cap <= 10) return '#ff6b66';
  if (cap <= 20) return '#f5a93a';
  return '#2fd5a0';
}

export const BatteryHubPage: FC = () => {
  const { t } = useTranslation();
  const [state, setState] = useState<BatteryHubState>(DEFAULT_STATE);
  const [loading, setLoading] = useState(true);
  const [scanning, setScanning] = useState(false);
  const [inspectItems, setInspectItems] = useState<HidInspectItem[] | null>(null);

  const loadState = useCallback(async () => {
    try {
      const res = await bridgeRequest<BatteryHubState>('omni.battery.getState', undefined, { silent: true });
      if (res) setState((prev) => ({ ...prev, ...res }));
    } finally {
      setLoading(false);
    }
  }, []);

  useEffect(() => {
    void loadState();
  }, [loadState]);

  useBridgeEvent('omni.battery.updated', (raw) => {
    const payload = raw as { devices?: BatteryDeviceItem[] } | null;
    if (Array.isArray(payload?.devices)) {
      // The DLL is loaded on first enable. Only successful scans emit this event.
      setState((prev) => ({ ...prev, dllReady: true, devices: payload.devices! }));
    }
  });

  const patch = async (partial: Partial<BatteryHubState>) => {
    if (partial.enabled && !state.dllReady) {
      // Check the load result after enabling, before showing a missing-DLL warning.
      await bridgeRequest('omni.battery.setSettings', partial);
      await loadState();
      return;
    }
    setState((prev) => ({ ...prev, ...partial }));
    await bridgeRequest('omni.battery.setSettings', partial);
  };

  const handleScanNow = async () => {
    setScanning(true);
    try {
      const res = await bridgeRequest<{ devices?: BatteryDeviceItem[] }>('omni.battery.scanNow');
      if (Array.isArray(res?.devices)) {
        setState((prev) => ({ ...prev, devices: res.devices! }));
        toast.success(t('omni.batteryRefreshed', { count: res.devices.filter(hasBatteryReading).length }));
      }
    } finally {
      setScanning(false);
    }
  };

  const handleInspectHid = async () => {
    const res = await bridgeRequest<{ items?: HidInspectItem[] }>('omni.battery.inspectHid');
    if (Array.isArray(res?.items)) {
      setInspectItems(res.items);
    }
  };

  if (loading) return <PageSkeleton />;

  const devices = state.devices.filter(hasBatteryReading);
  return (
    <div style={{ display: 'flex', flexDirection: 'column', gap: 16 }}>
      <Card>
        <SettingRow
          label={t('omni.bhEnableLabel', 'Enable Peripheral Battery Monitor')}
          description={t('omni.bhEnableDesc')}
        >
          <Toggle id="omni-bh-enabled" checked={state.enabled} onChange={(v) => void patch({ enabled: v })} />
        </SettingRow>
      </Card>

      <DisabledCascade disabled={!state.enabled}>
        <SettingGroup title={t('omni.bhDevicesGroup', 'Connected & Paired Devices')}>
          <Card>
            <div style={{ display: 'flex', justifyContent: 'space-between', alignItems: 'center', marginBottom: 12 }}>
              <span style={{ fontSize: 13, color: 'var(--text-secondary)' }}>
                {!state.enabled || state.dllReady
                  ? t('omni.bhDetectedCount', { count: devices.length })
                  : t('omni.bhDllMissing', 'battery_core.dll not found')}
              </span>
              <div style={{ display: 'flex', gap: 8 }}>
                <Button variant="secondary" onClick={() => void handleInspectHid()}>
                  <Search size={14} /> {t('omni.bhInspectBtn', 'Inspect HID')}
                </Button>
                <Button variant="primary" disabled={scanning} onClick={() => void handleScanNow()}>
                  <RefreshCw size={14} /> {scanning ? t('omni.bhScanning', 'Scanning...') : t('omni.bhRefreshBtn', 'Refresh Now')}
                </Button>
              </div>
            </div>

            {devices.length === 0 ? (
              <div style={{ padding: '20px 0', textAlign: 'center', color: 'var(--text-muted)', fontSize: 13 }}>
                {t('omni.bhEmptyHint')}
              </div>
            ) : (
              <div style={{ display: 'grid', gridTemplateColumns: 'repeat(auto-fill, minmax(240px, 1fr))', gap: 12 }}>
                {devices.map((d) => {
                  const color = toneColor(d.capacity, d.charging, d.offline);
                  const pct = d.offline ? null : d.capacity;
                  return (
                    <div
                      key={d.id}
                      style={{
                        padding: '12px 14px',
                        borderRadius: 10,
                        border: '1px solid var(--border-subtle)',
                        background: 'var(--bg-secondary)',
                        opacity: d.offline ? 0.62 : 1,
                      }}
                    >
                      <div style={{ display: 'flex', alignItems: 'center', justifyContent: 'space-between', gap: 8 }}>
                        <div style={{ display: 'flex', alignItems: 'center', gap: 8, minWidth: 0 }}>
                          <span style={{ color }}><DeviceIcon type={d.deviceType} /></span>
                          <span title={d.name} style={{ fontWeight: 600, fontSize: 13.5, overflow: 'hidden', textOverflow: 'ellipsis', whiteSpace: 'nowrap' }}>
                            {d.name}
                          </span>
                        </div>
                        <span style={{ flexShrink: 0, minWidth: '4.8em', whiteSpace: 'nowrap', fontWeight: 700, fontSize: 14, color, fontVariantNumeric: 'tabular-nums', display: 'flex', alignItems: 'center', gap: 3 }}>
                          {d.charging && !d.offline && <Zap size={13} />}
                          {pct != null ? `${d.estimated ? '≈' : ''}${pct}%` : t('omni.bhSleep')}
                        </span>
                      </div>
                      <div style={{ height: 5, borderRadius: 3, background: pct == null ? 'transparent' : 'var(--border-subtle)', marginTop: 10, overflow: 'hidden' }}>
                        {pct != null && <div style={{ width: `${pct}%`, height: '100%', background: color, transition: 'width 0.3s ease' }} />}
                      </div>
                      <div style={{ display: 'flex', justifyContent: 'space-between', marginTop: 8, fontSize: 12, color: 'var(--text-muted)' }}>
                        <span>{d.driverId === 'usb-hid' ? 'USB HID' : `${d.driverId} · ${d.transport.toUpperCase()}`}</span>
                        <span>
                          {d.offline
                            ? t('omni.bhOffline', 'Offline')
                            : (d.charging
                              ? t('omni.bhCharging', 'Charging')
                              : (d.voltageMv ? `${(d.voltageMv / 1000).toFixed(2)}V` : t('omni.bhOnline', 'Online')))}
                        </span>
                      </div>
                    </div>
                  );
                })}
              </div>
            )}
          </Card>
        </SettingGroup>

        <SettingGroup title={t('omni.bhTrayGroup', 'Desktop Widget & Taskbar Icons')}>
          <Card>
            <SettingRow
              label={t('omni.bhShowDesktopWidgetLabel', 'Show desktop-layer top-right battery widget')}
              description={t('omni.bhShowDesktopWidgetDesc', 'Floats cleanly on the desktop top-right corner beneath all application windows without blocking any software. Right-click to switch monitors.')}
            >
              <Toggle id="omni-bh-show-desktop" checked={state.showDesktopWidget} onChange={(v) => void patch({ showDesktopWidget: v })} />
            </SettingRow>
            <SettingRow
              label={t('omni.bhShowTrayLabel', 'Show extra peripheral battery icons in system tray')}
              description={t('omni.bhShowTrayDesc', 'Optional BatteryHub multi-slot tray icons alongside the main EisbarTools tray icon.')}
            >
              <Toggle id="omni-bh-show-tray" checked={state.showTrayIcons} onChange={(v) => void patch({ showTrayIcons: v })} />
            </SettingRow>
            <SettingRow
              label={t('omni.bhTrayModeLabel', 'Tray icon display mode')}
              description={t('omni.bhTrayModeDesc', 'Per-device icons or a single combined tray icon with Acrylic flyout.')}
            >
              <Select
                value={state.trayMode}
                onChange={(v) => void patch({ trayMode: v as 'perDevice' | 'list' })}
                options={[
                  { value: 'perDevice', label: t('omni.bhModePerDevice', 'Separate icon per device') },
                  { value: 'list', label: t('omni.bhModeList', 'Single combined icon') },
                ]}
              />
            </SettingRow>
            <SettingRow label={t('omni.bhShowTypeLabel', 'Show device silhouette beside battery')}>
              <Toggle id="omni-bh-show-type" checked={state.showDeviceType} onChange={(v) => void patch({ showDeviceType: v })} />
            </SettingRow>
            <SettingRow label={t('omni.bhLaptopLabel', 'Include laptop system battery')}>
              <Toggle id="omni-bh-laptop" checked={state.includeLaptopBattery} onChange={(v) => void patch({ includeLaptopBattery: v })} />
            </SettingRow>
            <SettingRow
              label={t('omni.bhBleLabel', 'Enable direct BLE GATT battery reading')}
              description={t('omni.bhBleDesc', 'Reads standard 0x180F Battery Service for BLE peripherals not reported by Windows.')}
            >
              <Toggle id="omni-bh-ble" checked={state.includeBleGatt} onChange={(v) => void patch({ includeBleGatt: v })} />
            </SettingRow>
            <SettingRow
              label={t('omni.bhLowNotifyLabel', 'Low battery tray notification')}
              description={t('omni.bhLowNotifyDesc', 'Alerts when any device drops below threshold with 30-min cooldown.')}
            >
              <Toggle id="omni-bh-low-notify" checked={state.lowBatteryNotify} onChange={(v) => void patch({ lowBatteryNotify: v })} />
            </SettingRow>
            <SettingRow label={t('omni.bhLowThresholdLabel', 'Low battery threshold (%)')}>
              <NumberInput
                value={state.lowBatteryThreshold}
                min={5}
                max={50}
                onChange={(v) => void patch({ lowBatteryThreshold: v })}
              />
            </SettingRow>
            <SettingRow label={t('omni.bhPollSecLabel', 'Polling interval (seconds)')}>
              <NumberInput
                value={state.pollSeconds}
                min={10}
                max={600}
                onChange={(v) => void patch({ pollSeconds: v })}
              />
            </SettingRow>
          </Card>
        </SettingGroup>

        {inspectItems && (
          <SettingGroup title={t('omni.bhInspectGroup', 'Local HID Channel Inspector')}>
            <Card>
              <div style={{ maxHeight: 240, overflow: 'auto', fontFamily: 'var(--font-mono)', fontSize: 12 }}>
                {inspectItems.map((it, idx) => (
                  <div key={idx} style={{ padding: '6px 0', borderBottom: '1px solid var(--border-subtle)' }}>
                    <strong>
                      0x{it.vendorId.toString(16).padStart(4, '0').toUpperCase()}:
                      0x{it.productId.toString(16).padStart(4, '0').toUpperCase()}
                    </strong>{' '}
                    {it.productName || '(Unnamed)'} [{it.manufacturer || '-'}] — {it.channels.length} ch
                  </div>
                ))}
              </div>
            </Card>
          </SettingGroup>
        )}
      </DisabledCascade>
    </div>
  );
};
