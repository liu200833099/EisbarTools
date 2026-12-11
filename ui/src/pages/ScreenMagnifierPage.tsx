/* ─────────────────────────────────────────────────────────────────────────────
 * ScreenMagnifierPage.tsx — Middle-click Windows Magnification lens settings
 * ───────────────────────────────────────────────────────────────────────────── */

import { useEffect, useState, type FC } from 'react';
import { useTranslation } from 'react-i18next';
import {
  Card,
  DisabledCascade,
  NumberInput,
  PageSkeleton,
  SettingGroup,
  SettingRow,
  Toggle,
} from '../components/UIKit';
import { bridgeRequest } from '../hooks/useBridge';

interface MagnifierState {
  enabled: boolean;
  zoomFactor: number;
  lensWidth: number;
  lensHeight: number;
  triggerOnMiddleMouse: boolean;
}

export const ScreenMagnifierPage: FC = () => {
  const { t } = useTranslation();
  const [state, setState] = useState<MagnifierState | null>(null);

  useEffect(() => {
    void bridgeRequest<MagnifierState>('omni.magnifier.getState', undefined, { silent: true })
      .then((res) => { if (res) setState(res); });
  }, []);

  if (!state) return <PageSkeleton />;

  const patch = async (partial: Partial<MagnifierState>) => {
    setState((prev) => (prev ? { ...prev, ...partial } : prev));
    await bridgeRequest('omni.magnifier.setSettings', partial);
  };

  return (
    <div style={{ display: 'flex', flexDirection: 'column', gap: 16 }}>
      <Card>
        <SettingRow
          label={t('omni.mgEnableLabel', 'Enable Middle-Click Screen Magnifier')}
          description={t('omni.mgEnableDesc', 'Hold middle mouse button for live magnification via Windows Magnification API with zero mouse hook conflicts.')}
        >
          <Toggle id="omni-mg-enabled" checked={state.enabled} onChange={(v) => void patch({ enabled: v })} />
        </SettingRow>
      </Card>

      <DisabledCascade disabled={!state.enabled}>
        <SettingGroup title={t('omni.mgParamsGroup', 'Magnifier Lens Parameters')}>
          <Card>
            <SettingRow label={t('omni.mgTriggerMiddle', 'Trigger while holding middle mouse button')}>
              <Toggle id="omni-mg-middle" checked={state.triggerOnMiddleMouse} onChange={(v) => void patch({ triggerOnMiddleMouse: v })} />
            </SettingRow>
            <SettingRow label={t('omni.mgZoomFactor', 'Zoom factor (1.5x ~ 6.0x)')}>
              <NumberInput
                value={state.zoomFactor}
                min={1.5}
                max={6}
                step={0.5}
                onChange={(v) => void patch({ zoomFactor: v })}
              />
            </SettingRow>
            <SettingRow label={t('omni.mgLensWidth', 'Lens width (px)')}>
              <NumberInput
                value={state.lensWidth}
                min={160}
                max={900}
                step={20}
                onChange={(v) => void patch({ lensWidth: v })}
              />
            </SettingRow>
            <SettingRow label={t('omni.mgLensHeight', 'Lens height (px)')}>
              <NumberInput
                value={state.lensHeight}
                min={120}
                max={600}
                step={20}
                onChange={(v) => void patch({ lensHeight: v })}
              />
            </SettingRow>
          </Card>
        </SettingGroup>
      </DisabledCascade>
    </div>
  );
};
