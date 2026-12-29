/* @vitest-environment jsdom */

import { act, cleanup, fireEvent, render, screen } from '@testing-library/react';
import { afterEach, describe, expect, it, vi } from 'vitest';
import { toast } from 'sonner';
import { BatteryHubPage, type BatteryDeviceItem } from './BatteryHubPage';
import { OmniBatteryFlyoutSection } from '../tray/OmniBatteryFlyoutSection';
import { bridgeRequest, useBridgeEvent } from '../hooks/useBridge';

vi.mock('react-i18next', () => ({
  useTranslation: () => ({
    t: (key: string, options?: { count?: number }) => options?.count == null ? key : `${key} ${options.count}`,
    i18n: { language: 'en' },
  }),
}));

vi.mock('sonner', () => ({ toast: { success: vi.fn() } }));

vi.mock('../hooks/useBridge', () => ({
  bridgeRequest: vi.fn(),
  useBridgeEvent: vi.fn(),
}));

function keyboard(id: string, capacity: number | null, estimated = false): BatteryDeviceItem {
  return {
    id, name: id, capacity, deviceType: 'keyboard', transport: 'hid',
    driverId: capacity == null ? 'usb-hid' : 'hid-power-page',
    estimated,
    offline: false, charging: false, voltageMv: null, vendorId: null, productId: null, readAtMs: 1,
  };
}

const legacyReceiver = { ...keyboard('HS6209', 56, true), charging: true, driverId: 'onmicro-b5' };

afterEach(() => {
  cleanup();
  vi.clearAllMocks();
});

describe('Peripheral battery displays', () => {
  it('hides unreported and invalid readings but keeps sleep and a real 0% in settings', async () => {
    vi.mocked(bridgeRequest).mockResolvedValueOnce({
      enabled: true,
      devices: [
        legacyReceiver,
        keyboard('USB receiver', null),
        keyboard('Negative', -1),
        keyboard('Out of range', 101),
        { ...keyboard('Missing', 0), capacity: undefined },
        keyboard('Wired', 0),
        { ...keyboard('Sleeping', 63), offline: true },
      ],
    });
    render(<BatteryHubPage />);
    expect(await screen.findByText('omni.bhDetectedCount 2')).toBeDefined();
    expect(screen.queryByText('USB receiver')).toBeNull();
    expect(screen.queryByText('HS6209')).toBeNull();
    expect(screen.queryByText('omni.bhCharging')).toBeNull();
    expect(screen.getByText('omni.bhSleep')).toBeDefined();
    expect(screen.queryByText('63%')).toBeNull();
    expect(screen.getByText('0%')).toBeDefined();
  });

  it('clears stale rows and reports only displayable devices on manual refresh', async () => {
    vi.mocked(bridgeRequest)
      .mockResolvedValueOnce({ enabled: true, devices: [keyboard('Wired', 88)] })
      .mockResolvedValueOnce({ devices: [legacyReceiver, keyboard('Wired', null)] });
    render(<BatteryHubPage />);
    expect(await screen.findByText('88%')).toBeDefined();
    fireEvent.click(screen.getByText('omni.bhRefreshBtn'));
    expect(await screen.findByText('omni.bhEmptyHint')).toBeDefined();
    expect(screen.getByText('omni.bhDetectedCount 0')).toBeDefined();
    expect(screen.queryByText('Wired')).toBeNull();
    expect(toast.success).toHaveBeenCalledWith('omni.batteryRefreshed 0');
  });

  it('marks estimated readings and retains the charging state in settings', async () => {
    vi.mocked(bridgeRequest).mockResolvedValueOnce({
      enabled: true,
      devices: [
        { ...keyboard('Estimated charging', 56, true), charging: true },
        keyboard('Estimated full', 100, true),
        keyboard('Exact reading', 48),
      ],
    });
    render(<BatteryHubPage />);
    expect(await screen.findByText('≈56%')).toBeDefined();
    const fullPercent = screen.getByText('≈100%');
    expect(fullPercent).toBeDefined();
    expect((fullPercent as HTMLElement).style.whiteSpace).toBe('nowrap');
    expect(screen.getByText('48%')).toBeDefined();
    expect(screen.getByText('omni.bhCharging')).toBeDefined();
    expect(screen.getByText('≈56%').querySelector('.lucide-zap')).toBeDefined();
    expect(screen.getByText('≈100%').querySelector('.lucide-zap')).toBeNull();
  });

  it('recognizes a successful scan when the battery DLL loads on first enable', async () => {
    vi.mocked(bridgeRequest)
      .mockResolvedValueOnce({ enabled: false, dllReady: false, devices: [] })
      .mockResolvedValueOnce({ success: true })
      .mockResolvedValueOnce({ enabled: true, dllReady: true, devices: [] });
    render(<BatteryHubPage />);
    await screen.findByText('omni.bhEmptyHint');
    expect(screen.queryByText('omni.bhDllMissing')).toBeNull();
    await act(async () => { fireEvent.click(document.getElementById('omni-bh-enabled')!); });
    expect(bridgeRequest).toHaveBeenCalledWith('omni.battery.setSettings', { enabled: true });
    expect(screen.queryByText('omni.bhDllMissing')).toBeNull();
    expect((document.getElementById('omni-bh-enabled') as HTMLInputElement).checked).toBe(true);
    const update = vi.mocked(useBridgeEvent).mock.calls.find(([key]) => key === 'omni.battery.updated')![1];
    act(() => update({ devices: [legacyReceiver, keyboard('USB receiver', null), keyboard('Wired', 89)] }));
    expect(screen.queryByText('USB receiver')).toBeNull();
    expect(screen.getByText('89%')).toBeDefined();
    expect(screen.getByText('omni.bhDetectedCount 1')).toBeDefined();
    expect(screen.queryByText('omni.bhDllMissing')).toBeNull();
  });

  it('shows a missing-DLL error if the monitor is enabled and loading failed', async () => {
    vi.mocked(bridgeRequest).mockResolvedValueOnce({ enabled: true, dllReady: false, devices: [] });
    render(<BatteryHubPage />);
    expect(await screen.findByText('omni.bhDllMissing')).toBeDefined();
  });

  it('keeps Microsoft devices in the HID inspector', async () => {
    vi.mocked(bridgeRequest)
      .mockResolvedValueOnce({ enabled: true, dllReady: true, devices: [] })
      .mockResolvedValueOnce({ items: [{ vendorId: 0x045e, productId: 0x0745, productName: 'Receiver', channels: [] }] });
    render(<BatteryHubPage />);
    fireEvent.click(await screen.findByText('omni.bhInspectBtn'));
    expect(await screen.findByText(/0x045E:\s*0x0745/)).toBeDefined();
  });

  it('reloads the cached scan when the tray reopens after hidden USB changes', async () => {
    vi.mocked(bridgeRequest)
      .mockResolvedValueOnce({ batteryEnabled: false, batteries: [] })
      .mockResolvedValueOnce({ batteryEnabled: true, batteries: [legacyReceiver, keyboard('USB receiver', null)] })
      .mockResolvedValueOnce({ batteryEnabled: true, batteries: [keyboard('Wired', 81)] });
    const view = render(<OmniBatteryFlyoutSection />);
    await act(async () => { window.dispatchEvent(new CustomEvent('tray:show')); });
    expect(view.container.querySelector('.omni-flyout-box')).toBeNull();
    await act(async () => { window.dispatchEvent(new CustomEvent('tray:show')); });
    expect(screen.getByText('81%')).toBeDefined();
    expect(screen.queryByText('USB receiver')).toBeNull();
    view.unmount();
    window.dispatchEvent(new CustomEvent('tray:show'));
    expect(bridgeRequest).toHaveBeenCalledTimes(3);
  });

  it('keeps valid devices beyond the sixth and removes missing readings in the flyout', async () => {
    const devices = [
      { ...keyboard('Bluetooth', 72), transport: 'bluetooth', driverId: 'win-bluetooth' },
      ...[0, 12, 34, 56, 78, 99].map((pct) => keyboard(`Wired ${pct}`, pct)),
      legacyReceiver,
      keyboard('USB receiver', null),
      { ...keyboard('Sleeping', null), offline: true },
    ];
    vi.mocked(bridgeRequest).mockResolvedValueOnce({ batteryEnabled: true, batteries: devices });
    render(<OmniBatteryFlyoutSection />);
    expect(await screen.findByText('99%')).toBeDefined();
    expect(screen.queryByText('HS6209')).toBeNull();
    expect(screen.queryByText('USB receiver')).toBeNull();
    expect(screen.queryByText('Sleeping')).toBeNull();
    expect(screen.getByText('72%')).toBeDefined();
    expect(screen.getByText('0%')).toBeDefined();

    const update = vi.mocked(useBridgeEvent).mock.calls.find(([key]) => key === 'omni.battery.updated')![1];
    act(() => update({ devices: [keyboard('USB receiver', 48)] }));
    expect(screen.getByText('48%')).toBeDefined();
    act(() => update({ devices: [legacyReceiver, keyboard('USB receiver', null)] }));
    expect(document.querySelector('.omni-flyout-bat-list')).toBeNull();
  });

  it('marks estimated values in the tray without clipping ≈100%', async () => {
    vi.mocked(bridgeRequest).mockResolvedValueOnce({
      batteryEnabled: true,
      batteries: [
        { ...keyboard('Estimated charging', 56, true), charging: true },
        keyboard('Estimated full', 100, true),
        keyboard('Exact reading', 48),
        keyboard('USB receiver', null),
      ],
    });
    render(<OmniBatteryFlyoutSection />);
    expect(await screen.findByText('≈56%')).toBeDefined();
    expect(screen.getByText('≈100%')).toBeDefined();
    expect(screen.getByText('48%')).toBeDefined();
    expect(screen.queryByText('USB receiver')).toBeNull();
    const chargedRow = screen.getByText('Estimated charging').closest('.omni-bat-row');
    expect(chargedRow?.querySelector('.omni-bat-bolt')).toBeDefined();
    const fullRow = screen.getByText('Estimated full').closest('.omni-bat-row');
    expect(fullRow?.querySelector('.omni-bat-bolt')).toBeNull();
    const percent = fullRow?.querySelector('.omni-bat-pct') as HTMLElement;
    expect(percent.style.whiteSpace).toBe('nowrap');
    expect(percent.style.minWidth).toBe('4.6em');
  });
});
