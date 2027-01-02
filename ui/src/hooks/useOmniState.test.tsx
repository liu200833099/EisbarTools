/* @vitest-environment jsdom */
import { act, cleanup, fireEvent, render, renderHook, screen, waitFor } from '@testing-library/react';
import { afterEach, expect, it, vi } from 'vitest';
import { ScreenMagnifierPage } from '../pages/ScreenMagnifierPage';
import { SystemAutoPage } from '../pages/SystemAutoPage';
import { QuickHidePage } from '../pages/QuickHidePage';
import { PerfGuardPage } from '../pages/PerfGuardPage';
import { bridgeRequest } from './useBridge';
import { useOmniState } from './useOmniState';

vi.mock('react-i18next', () => ({ useTranslation: () => ({ t: (key: string) => key }) }));
vi.mock('./useBridge', () => ({ bridgeRequest: vi.fn(), useBridgeEvent: vi.fn() }));

const request = vi.mocked(bridgeRequest);
const snapshot = { enabled: false, zoomFactor: 2, lensWidth: 240, lensHeight: 180, triggerOnMiddleMouse: true };
afterEach(() => {
  cleanup();
  request.mockReset();
});

it.each([SystemAutoPage, QuickHidePage, PerfGuardPage, ScreenMagnifierPage])(
  'offers retry instead of rendering an empty host response in %s', async (Page) => {
    request.mockResolvedValueOnce({});
    render(<Page />);
    expect((await screen.findByRole('alert')).textContent).toContain('general.loadFailed');
  },
);

it('retries a rejected read and restores the actual host value after a rejected toggle', async () => {
  request.mockRejectedValueOnce(new Error('offline')).mockResolvedValueOnce(snapshot)
    .mockRejectedValueOnce(new Error('write failed')).mockResolvedValueOnce(snapshot);
  render(<ScreenMagnifierPage />);
  fireEvent.click(await screen.findByRole('button', { name: 'common.refresh' }));
  await screen.findByText('omni.mgEnableLabel');
  expect(screen.queryByRole('alert')).toBeNull();
  const toggle = document.getElementById('omni-mg-enabled') as HTMLInputElement;
  await act(async () => { fireEvent.click(toggle); });
  expect(request).toHaveBeenCalledWith('omni.magnifier.setSettings', { enabled: true });
  expect(toggle.checked).toBe(false);
});

it('ignores an older response arriving after a refresh', async () => {
  let resolveOld!: (data: typeof snapshot) => void;
  request.mockReturnValueOnce(new Promise(resolve => { resolveOld = resolve; }))
    .mockResolvedValueOnce({ ...snapshot, enabled: true });
  const { result } = renderHook(() => useOmniState<typeof snapshot>('magnifier'));
  await act(async () => { await result.current.loadState(); });
  await act(async () => { resolveOld(snapshot); });
  expect(result.current.state?.enabled).toBe(true);
});

it('does not overwrite a newer edit with an earlier read', async () => {
  let resolveOld!: (data: typeof snapshot) => void;
  request.mockResolvedValueOnce(snapshot)
    .mockReturnValueOnce(new Promise(resolve => { resolveOld = resolve; }))
    .mockResolvedValueOnce({ success: true });
  const { result } = renderHook(() => useOmniState<typeof snapshot>('magnifier'));
  await waitFor(() => expect(result.current.state).toEqual(snapshot));
  await act(async () => {
    const oldRead = result.current.loadState();
    await result.current.patch({ enabled: true });
    resolveOld(snapshot);
    await oldRead;
  });
  expect(result.current.state?.enabled).toBe(true);
});
