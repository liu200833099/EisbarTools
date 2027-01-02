import { useTranslation } from 'react-i18next';
import { Button } from './UIKit';

export function OmniLoadError({ retry }: { retry: () => Promise<void> }) {
  const { t } = useTranslation();
  return (
    <div role="alert">
      {t('general.loadFailed')}{' '}
      <Button variant="secondary" onClick={() => void retry()}>{t('common.refresh')}</Button>
    </div>
  );
}
