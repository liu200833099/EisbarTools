import { useCallback, useEffect, useRef, useState } from 'react';
import { bridgeRequest } from './useBridge';

type Module = 'systemAuto' | 'perfGuard' | 'quickHide' | 'magnifier';

export function useOmniState<T extends { enabled: boolean }>(
  module: Module,
  loadDetails?: (state: T, current: () => boolean) => Promise<void>,
) {
  const [state, setState] = useState<T | null>(null);
  const [loadFailed, setLoadFailed] = useState(false);
  const revision = useRef(0);
  const write = useRef(0);

  const loadState = useCallback(() => {
    const request = ++revision.current;
    const previousWrite = write.current;
    const current = () => request === revision.current;
    return bridgeRequest<T>(`omni.${module}.getState`, undefined, { silent: true })
      .then(async (next) => {
        if (!current() || previousWrite !== write.current) return;
        // The browser fallback and unsupported host methods may return {}.
        if (typeof next?.enabled !== 'boolean') {
          setLoadFailed(true);
          return;
        }
        setState(next);
        setLoadFailed(false);
        await loadDetails?.(next, current);
      })
      .catch(() => { if (current()) setLoadFailed(true); });
  }, [module, loadDetails]);

  useEffect(() => {
    void loadState();
    return () => { ++revision.current; ++write.current; };
  }, [loadState]);

  const patch = async (partial: Partial<T>) => {
    const request = ++write.current;
    setState(prev => prev && { ...prev, ...partial });
    try {
      const result = await bridgeRequest<{ success?: boolean }>(`omni.${module}.setSettings`, partial);
      if (result?.success !== false) return;
    } catch {
      // The bridge already reports the write failure. Reload the host's value.
    }
    if (request === write.current) await loadState();
  };

  return { state, setState, loadState, loadFailed, patch };
}
