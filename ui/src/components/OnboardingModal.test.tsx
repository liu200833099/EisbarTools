/* @vitest-environment jsdom */

import { act, cleanup, fireEvent, render, screen } from '@testing-library/react';
import { afterEach, beforeEach, describe, expect, it, vi } from 'vitest';
import { OnboardingModal } from './OnboardingModal';

// Mock i18next
vi.mock('react-i18next', () => ({
  useTranslation: () => ({
    t: (key: string, options?: string | Record<string, unknown>) => {
      if (options && typeof options === 'object' && options.current && options.total) {
        return `Step ${options.current} of ${options.total}`;
      }
      return key;
    },
  }),
}));

describe('OnboardingModal', () => {
  const onCompleteMock = vi.fn();

  beforeEach(() => {
    vi.clearAllMocks();
  });

  afterEach(() => {
    cleanup();
  });

  it('presents the eight available modules before the setup tips', () => {
    const { container } = render(<OnboardingModal onComplete={onCompleteMock} />);
    expect(screen.getByRole('dialog', { name: 'onboarding.welcomeTitle' })).toBeTruthy();
    const cards = container.querySelectorAll('.onboarding__feature-name');
    expect(Array.from(cards, card => card.textContent)).toEqual([
      'nav.battery_hub', 'nav.quick_hide', 'nav.system_auto', 'nav.perf_guard',
      'onboarding.featureSearch', 'onboarding.featureCapture', 'nav.clipboard', 'onboarding.featureGesture',
    ]);
    expect(screen.queryByRole('button', { name: 'onboarding.prev' })).toBeNull();
    expect(screen.queryByRole('heading', { name: 'onboarding.completeTitle' })).toBeNull();
  });

  it('shows the setup, privacy and update tips, then finishes from the second step', () => {
    render(<OnboardingModal onComplete={onCompleteMock} />);
    fireEvent.click(screen.getByRole('button', { name: 'onboarding.next' }));
    expect(screen.getByRole('dialog', { name: 'onboarding.completeTitle' })).toBeTruthy();
    for (const key of ['onboarding.completeTipModules', 'onboarding.shortcutsSubtitle',
      'general.privacyGuaranteeBanner', 'general.checkUpdatesDesc']) {
      expect(screen.getByText(key).closest('[aria-hidden="false"]')).toBeTruthy();
    }
    fireEvent.click(screen.getByRole('button', { name: 'onboarding.startButton' }));
    expect(onCompleteMock).toHaveBeenCalledTimes(1);
  });

  it('keeps buttons, step indicators and the active heading in sync', () => {
    render(<OnboardingModal onComplete={onCompleteMock} />);
    const first = screen.getByRole('button', { name: 'Step 1 of 2' });
    const second = screen.getByRole('button', { name: 'Step 2 of 2' });
    expect(first.getAttribute('aria-current')).toBe('step');
    fireEvent.click(second);
    expect(second.getAttribute('aria-current')).toBe('step');
    expect(first.hasAttribute('aria-current')).toBe(false);
    expect(document.activeElement).toBe(screen.getByRole('heading', { name: 'onboarding.completeTitle' }));
    fireEvent.click(screen.getByRole('button', { name: 'onboarding.prev' }));
    expect(first.getAttribute('aria-current')).toBe('step');
    expect(document.activeElement).toBe(screen.getByRole('heading', { name: 'onboarding.welcomeTitle' }));
  });

  it('clamps arrow navigation at both ends and handles Escape only outside IME composition', () => {
    render(<OnboardingModal onComplete={onCompleteMock} />);
    fireEvent.keyDown(window, { key: 'ArrowLeft' });
    fireEvent.keyDown(window, { key: 'ArrowRight', isComposing: true });
    expect(screen.getByRole('dialog', { name: 'onboarding.welcomeTitle' })).toBeTruthy();
    fireEvent.keyDown(window, { key: 'ArrowRight' });
    fireEvent.keyDown(window, { key: 'ArrowRight' });
    expect(screen.getByRole('dialog', { name: 'onboarding.completeTitle' })).toBeTruthy();
    fireEvent.keyDown(window, { key: 'ArrowLeft' });
    expect(screen.getByRole('dialog', { name: 'onboarding.welcomeTitle' })).toBeTruthy();
    fireEvent.keyDown(window, { key: 'Escape', isComposing: true });
    expect(onCompleteMock).not.toHaveBeenCalled();
    fireEvent.keyDown(window, { key: 'Escape' });
    expect(onCompleteMock).toHaveBeenCalledTimes(1);
  });

  it('returns focus to the control which opened the guide', () => {
    const { getByRole } = render(<button>Open guide</button>);
    const opener = getByRole('button');
    opener.focus();
    const dialog = render(<OnboardingModal onComplete={onCompleteMock} />);
    expect(document.activeElement).toBe(screen.getByRole('heading'));
    dialog.unmount();
    expect(document.activeElement).toBe(opener);
  });

  it('wraps focus in either direction without entering the hidden step', () => {
    render(<OnboardingModal onComplete={onCompleteMock} />);
    const first = screen.getByRole('button', { name: 'onboarding.skip' });
    const last = screen.getByRole('button', { name: 'onboarding.next' });
    first.focus();
    fireEvent.keyDown(first, { key: 'Tab', shiftKey: true });
    expect(document.activeElement).toBe(last);
    fireEvent.keyDown(last, { key: 'Tab' });
    expect(document.activeElement).toBe(first);
  });

  it('triggers onComplete when clicking the skip button', async () => {
    render(<OnboardingModal onComplete={onCompleteMock} />);

    const skipButton = screen.getByRole('button', { name: /onboarding\.skip/i });
    await act(async () => {
      fireEvent.click(skipButton);
    });

    expect(onCompleteMock).toHaveBeenCalledTimes(1);
  });

  it('triggers onComplete when clicking the backdrop, but not when clicking inside the card', async () => {
    const { container } = render(<OnboardingModal onComplete={onCompleteMock} />);

    const card = container.querySelector('.onboarding__card');
    expect(card).toBeTruthy();
    if (card) {
      await act(async () => {
        fireEvent.click(card);
      });
      expect(onCompleteMock).not.toHaveBeenCalled();
    }

    const backdrop = container.querySelector('.onboarding');
    expect(backdrop).toBeTruthy();
    if (backdrop) {
      await act(async () => {
        fireEvent.click(backdrop);
      });
      expect(onCompleteMock).toHaveBeenCalledTimes(1);
    }
  });

  it('does NOT close when mousedown starts inside onboarding card and mouseup/click lands on backdrop (#101)', async () => {
    const { container } = render(<OnboardingModal onComplete={onCompleteMock} />);

    const card = container.querySelector('.onboarding__card') as HTMLElement;
    const backdrop = container.querySelector('.onboarding') as HTMLElement;
    expect(card).toBeTruthy();
    expect(backdrop).toBeTruthy();

    await act(async () => {
      fireEvent.mouseDown(card);
      fireEvent.mouseUp(backdrop);
      fireEvent.click(backdrop);
    });
    expect(onCompleteMock).not.toHaveBeenCalled();

    await act(async () => {
      fireEvent.mouseDown(backdrop);
      fireEvent.mouseUp(backdrop);
      fireEvent.click(backdrop);
    });
    expect(onCompleteMock).toHaveBeenCalledTimes(1);
  });

  it('stops propagation of mouse wheel events on the backdrop', () => {
    const { container } = render(<OnboardingModal onComplete={onCompleteMock} />);
    const backdrop = container.querySelector('.onboarding');
    expect(backdrop).toBeTruthy();
    if (backdrop) {
      const event = new Event('wheel', { bubbles: true, cancelable: true });
      const stopSpy = vi.spyOn(event, 'stopPropagation');
      fireEvent(backdrop, event);
      expect(stopSpy).toHaveBeenCalled();
    }
  });
});
