/* @vitest-environment jsdom */
import { act, cleanup, fireEvent, render, screen } from '@testing-library/react';
import { afterEach, describe, expect, it, vi } from 'vitest';
import { isBuiltinPluginId, ROUTE_MAP } from '../config/routes';
import { DEEP_SETTINGS_INDEX } from '../config/settingsSearchIndex';
import type en from '../i18n/locales/en.json';
import { InputFeedbackPage } from './InputFeedbackPage';

const request = vi.fn();
const listeners = new Map<string, (data: unknown) => void>();
vi.mock('../hooks/useBridge', () => ({
  bridgeRequest: (...args: unknown[]) => request(...args),
  useBridgeEvent: (event: string, listener: (data: unknown) => void) => listeners.set(event, listener),
}));
vi.mock('react-i18next', () => ({ useTranslation: () => ({ t: (key: string) => key }) }));

const defaults = {
  desktop_pet: false, mouse_sound: false, keyboard_sound: false,
  petScale: 100, mouseVolume: 50, keyboardVolume: 50,
};
const cases = [
  { plugin: 'desktop_pet', field: 'petScale', enableKey: 'petEnableLabel', min: 50, max: 200 },
  { plugin: 'mouse_sound', field: 'mouseVolume', enableKey: 'mouseSoundEnableLabel', min: 0, max: 100 },
  { plugin: 'keyboard_sound', field: 'keyboardVolume', enableKey: 'keyboardSoundEnableLabel', min: 0, max: 100 },
] as const;

afterEach(() => {
  cleanup();
  listeners.clear();
  request.mockReset();
});

describe('Input feedback tools', () => {
  it.each(cases)('gates $plugin independently and sends only its changed field', async ({ plugin, field, enableKey, min, max }) => {
    let state = { ...defaults };
    request.mockImplementation(async (_method: string, patch?: Partial<typeof defaults>) => {
      state = { ...state, ...patch };
      return state;
    });
    render(<InputFeedbackPage plugin={plugin} />);
    const input = await screen.findByRole<HTMLInputElement>('textbox', { name: `omni.${field}` });
    expect(request).toHaveBeenCalledWith('omni.feedback.getState', undefined, { silent: true });
    expect(input.disabled).toBe(true);
    expect(input.value).toBe(String(defaults[field]));

    const toggle = screen.getByRole('checkbox', { name: `omni.${enableKey}` });
    await act(async () => { fireEvent.click(toggle); });
    expect(input.disabled).toBe(false);
    for (const value of [min - 1, max + 1]) {
      fireEvent.change(input, { target: { value: String(value) } });
      await act(async () => { fireEvent.blur(input); });
    }
    await act(async () => { fireEvent.click(toggle); });
    expect(input.disabled).toBe(true);
    expect(request.mock.calls.slice(1)).toEqual([
      ['omni.feedback.setSettings', { [plugin]: true }],
      ['omni.feedback.setSettings', { [field]: min }],
      ['omni.feedback.setSettings', { [field]: max }],
      ['omni.feedback.setSettings', { [plugin]: false }],
    ]);
  });

  it('uses the returned settings and restores the last value if saving fails', async () => {
    request.mockResolvedValueOnce(defaults)
      .mockResolvedValueOnce({ ...defaults, mouse_sound: true, mouseVolume: 0 })
      .mockRejectedValueOnce(new Error('save failed'));
    render(<InputFeedbackPage plugin="mouse_sound" />);
    const toggle = await screen.findByRole('checkbox');
    await act(async () => { fireEvent.click(toggle); });
    const input = screen.getByRole<HTMLInputElement>('textbox');
    expect(input.value).toBe('0');
    await act(async () => { fireEvent.change(input, { target: { value: '75' } }); });
    expect(input.value).toBe('0');
  });

  it('keeps the reset state even when an older volume change finishes later', async () => {
    const enabled = { ...defaults, keyboard_sound: true, keyboardVolume: 20 };
    let finishSave!: (value: typeof enabled) => void;
    request.mockResolvedValueOnce(enabled)
      .mockReturnValueOnce(new Promise<typeof enabled>((resolve) => { finishSave = resolve; }));
    render(<InputFeedbackPage plugin="keyboard_sound" />);
    const input = await screen.findByRole<HTMLInputElement>('textbox');
    fireEvent.change(input, { target: { value: '65' } });
    expect(request).toHaveBeenCalledWith('omni.feedback.setSettings', { keyboardVolume: 65 });
    act(() => listeners.get('omni.feedback.changed')!(defaults));
    await act(async () => { finishSave({ ...enabled, keyboardVolume: 65 }); });
    expect(screen.getByRole<HTMLInputElement>('checkbox').checked).toBe(false);
    expect(input.disabled).toBe(true);
    expect(input.value).toBe('50');
  });

  it('registers searchable core tools with settings and plugin copy in all 16 locales', () => {
    const locales = import.meta.glob<{ default: typeof en }>('../i18n/locales/*.json', { eager: true });
    expect(Object.keys(locales)).toHaveLength(16);
    for (const { plugin, field, enableKey } of cases) {
      expect(isBuiltinPluginId(plugin)).toBe(true);
      expect(ROUTE_MAP.get(plugin)).toMatchObject({ category: 'core_tools', requiresPlugin: plugin });
      expect(DEEP_SETTINGS_INDEX.find((item) => item.navId === plugin)?.labelKey).toBe(`omni.${field}`);
      for (const [file, { default: data }] of Object.entries(locales)) {
        const item = data.plugins.items[plugin];
        const values = [data.nav[plugin], data.navSubtitle[plugin], data.sidebar[`kw_${plugin}`],
          item.name, item.description, data.omni[enableKey], data.omni[field]];
        for (const value of values) expect(value, `${file}: ${plugin}`).toMatch(/\S/);
      }
    }
  });
});
