import { useEffect, useRef, useState, type FC } from 'react';
import { useTranslation } from 'react-i18next';
import { Card, DisabledCascade, NumberInput, PageSkeleton, SettingRow, Toggle } from '../components/UIKit';
import { bridgeRequest, useBridgeEvent } from '../hooks/useBridge';

interface FeedbackState {
  desktop_pet: boolean;
  mouse_sound: boolean;
  keyboard_sound: boolean;
  petScale: number;
  mouseVolume: number;
  keyboardVolume: number;
}

const SETTINGS = {
  desktop_pet: { enableKey: 'omni.petEnableLabel', field: 'petScale', min: 50, max: 200, defaultValue: 100 },
  mouse_sound: { enableKey: 'omni.mouseSoundEnableLabel', field: 'mouseVolume', min: 0, max: 100, defaultValue: 50 },
  keyboard_sound: { enableKey: 'omni.keyboardSoundEnableLabel', field: 'keyboardVolume', min: 0, max: 100, defaultValue: 50 },
} as const;

export const InputFeedbackPage: FC<{ plugin: keyof typeof SETTINGS }> = ({ plugin }) => {
  const { t } = useTranslation();
  const [state, setState] = useState<FeedbackState | null>(null);
  const [loadFailed, setLoadFailed] = useState(false);
  const revision = useRef(0);

  useBridgeEvent('omni.feedback.changed', (data) => {
    // Reset/import supersedes any request that was already in flight.
    ++revision.current;
    setState(data as FeedbackState);
    setLoadFailed(false);
  });

  useEffect(() => {
    let cancelled = false;
    const current = revision.current;
    void bridgeRequest<FeedbackState>('omni.feedback.getState', undefined, { silent: true })
      .then((result) => { if (!cancelled && current === revision.current) setState(result); })
      .catch(() => { if (!cancelled && current === revision.current) setLoadFailed(true); });
    return () => { cancelled = true; };
  }, []);

  if (loadFailed) return <div role="alert">{t('general.loadFailed')}</div>;
  if (!state) return <PageSkeleton />;

  const patch = async (partial: Partial<FeedbackState>) => {
    const current = ++revision.current;
    setState({ ...state, ...partial });
    try {
      const result = await bridgeRequest<FeedbackState>('omni.feedback.setSettings', partial);
      // NumberInput can issue several writes while typing. Ignore older snapshots.
      if (current === revision.current) setState(result);
    } catch {
      if (current === revision.current) setState(state);
    }
  };

  const { enableKey, field, min, max, defaultValue } = SETTINGS[plugin];
  const enabled = state[plugin];
  const label = t(`omni.${field}`);
  const toggleId = `omni-${plugin}-enabled`;
  return (
    <div style={{ display: 'flex', flexDirection: 'column', gap: 16 }}>
      <Card>
        <SettingRow
          label={<label htmlFor={toggleId}>{t(enableKey)}</label>}
          description={t(`plugins.items.${plugin}.description`)}
        >
          <Toggle id={toggleId} checked={enabled} onChange={(value) => void patch({ [plugin]: value })} />
        </SettingRow>
      </Card>
      <DisabledCascade disabled={!enabled}>
        <Card>
          <SettingRow label={label}>
            <NumberInput
              ariaLabel={label}
              value={state[field] ?? defaultValue}
              min={min}
              max={max}
              unit="%"
              disabled={!enabled}
              onChange={(value) => void patch({ [field]: Math.round(value) })}
            />
          </SettingRow>
        </Card>
      </DisabledCascade>
    </div>
  );
};
