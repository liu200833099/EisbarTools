/* ─────────────────────────────────────────────────────────────────────────────
 * OnboardingModal — EisbarTools 快速上手指南（仅用户主动点“重新打开”时展示）
 *
 * 2 步简洁指引：
 *   1. 核心能力全景（按需开启、外设电量卡片、老板键隐匿、系统自动化与桌面效率套件）
 *   2. 实用小贴士（默认低占用零热键抢占、托盘常驻、按需自设快捷键与安全更新）
 * ───────────────────────────────────────────────────────────────────────────── */

import { useEffect, useRef, useState, type FC } from 'react';
import { Button } from './UIKit';
import { useTranslation } from 'react-i18next';
import {
  BatteryCharging,
  EyeOff,
  Monitor,
  Activity,
  Search,
  Camera,
  ClipboardList,
  Mouse,
  ChevronRight,
  ChevronLeft,
  Check,
  Sparkles,
  Layers,
  Keyboard,
  ShieldCheck,
  RefreshCw,
} from 'lucide-react';
import './OnboardingModal.css';

interface Props {
  onComplete: () => void;
}

const TOTAL_STEPS = 2;

export const OnboardingModal: FC<Props> = ({ onComplete }) => {
  const { t } = useTranslation();
  const [step, setStep] = useState(0);
  const cardRef = useRef<HTMLDivElement>(null);
  const titleRefs = useRef<Array<HTMLHeadingElement | null>>([]);
  const onCompleteRef = useRef(onComplete);
  const mouseDownOnBackdropRef = useRef<boolean | null>(null);

  useEffect(() => {
    onCompleteRef.current = onComplete;
  }, [onComplete]);

  useEffect(() => {
    const previousFocus = document.activeElement instanceof HTMLElement
      ? document.activeElement
      : null;
    const focusableSelector = 'button:not([disabled]), [href], input:not([disabled]), select:not([disabled]), textarea:not([disabled]), [tabindex]:not([tabindex="-1"])';

    const onKeyDown = (event: KeyboardEvent) => {
      if (event.isComposing || event.keyCode === 229 || event.key === 'Process') return;
      if (event.key === 'Escape') {
        event.preventDefault();
        onCompleteRef.current();
      } else if (event.key === 'ArrowRight' || event.key === 'ArrowLeft') {
        event.preventDefault();
        const delta = event.key === 'ArrowRight' ? 1 : -1;
        setStep((current) => Math.max(0, Math.min(TOTAL_STEPS - 1, current + delta)));
      } else if (event.key === 'Tab' && cardRef.current) {
        const focusable = Array.from(
          cardRef.current.querySelectorAll<HTMLElement>(focusableSelector),
        ).filter((el) => !el.closest('[aria-hidden="true"]'));
        if (focusable.length === 0) return;
        const first = focusable[0];
        const last = focusable[focusable.length - 1];
        if (event.shiftKey && document.activeElement === first) {
          event.preventDefault();
          last.focus();
        } else if (!event.shiftKey && document.activeElement === last) {
          event.preventDefault();
          first.focus();
        }
      }
    };

    window.addEventListener('keydown', onKeyDown);
    return () => {
      window.removeEventListener('keydown', onKeyDown);
      previousFocus?.focus();
    };
  }, []);

  // Capture the opener before moving focus. A delayed initial focus could
  // otherwise put focus back on the hidden first step after fast navigation.
  useEffect(() => {
    titleRefs.current[step]?.focus();
  }, [step]);

  const next = () => {
    if (step < TOTAL_STEPS - 1) setStep(step + 1);
    else onComplete();
  };

  const prev = () => {
    if (step > 0) setStep(step - 1);
  };

  const getStepClass = (idx: number) => {
    if (idx === step) return 'onboarding__step onboarding__step--active';
    if (idx < step) return 'onboarding__step onboarding__step--prev';
    return 'onboarding__step onboarding__step--next';
  };

  return (
    <div
      className="onboarding"
      onMouseDown={(e) => {
        mouseDownOnBackdropRef.current = e.target === e.currentTarget;
      }}
      onClick={(e) => {
        const shouldClose =
          e.target === e.currentTarget && mouseDownOnBackdropRef.current !== false;
        mouseDownOnBackdropRef.current = null;
        if (shouldClose) {
          onComplete();
        }
      }}
      onWheel={(e) => {
        e.stopPropagation();
      }}
    >
      <div
        ref={cardRef}
        className="onboarding__card"
        role="dialog"
        aria-modal="true"
        aria-labelledby={`onboarding-step-${step}-title`}
        onClick={(e) => e.stopPropagation()}
        onWheel={(e) => e.stopPropagation()}
      >
        <div className="onboarding__glow" aria-hidden="true" />
        <button
          className="onboarding__skip"
          onClick={onComplete}
          aria-label={t('onboarding.skip')}
          title={t('onboarding.skip')}
        >
          {t('onboarding.skip')}
        </button>

        <div className="onboarding__body">
          {/* ── Step 0: EisbarTools 核心融合能力 ─────────────────────────── */}
          <div className={getStepClass(0)} aria-hidden={step !== 0} inert={step !== 0}>
            <h2
              id="onboarding-step-0-title"
              ref={(node) => { titleRefs.current[0] = node; }}
              tabIndex={-1}
              className="onboarding__title onboarding__title--standalone"
            >
              {t('onboarding.welcomeTitle')}
            </h2>
            <div className="onboarding__features">
              <div className="onboarding__feature-card">
                <div className="onboarding__feature-icon" aria-hidden="true">
                  <BatteryCharging size={19} />
                </div>
                <span className="onboarding__feature-name">{t('nav.battery_hub')}</span>
                <span className="onboarding__feature-desc">{t('navSubtitle.battery_hub')}</span>
              </div>
              <div className="onboarding__feature-card">
                <div className="onboarding__feature-icon" aria-hidden="true">
                  <EyeOff size={19} />
                </div>
                <span className="onboarding__feature-name">{t('nav.quick_hide')}</span>
                <span className="onboarding__feature-desc">{t('navSubtitle.quick_hide')}</span>
              </div>
              <div className="onboarding__feature-card">
                <div className="onboarding__feature-icon" aria-hidden="true">
                  <Monitor size={19} />
                </div>
                <span className="onboarding__feature-name">{t('nav.system_auto')}</span>
                <span className="onboarding__feature-desc">{t('navSubtitle.system_auto')}</span>
              </div>
              <div className="onboarding__feature-card">
                <div className="onboarding__feature-icon" aria-hidden="true">
                  <Activity size={19} />
                </div>
                <span className="onboarding__feature-name">{t('nav.perf_guard')}</span>
                <span className="onboarding__feature-desc">{t('navSubtitle.perf_guard')}</span>
              </div>
              <div className="onboarding__feature-card">
                <div className="onboarding__feature-icon" aria-hidden="true">
                  <Search size={19} />
                </div>
                <span className="onboarding__feature-name">{t('onboarding.featureSearch')}</span>
                <span className="onboarding__feature-desc">{t('onboarding.featureSearchDesc')}</span>
              </div>
              <div className="onboarding__feature-card">
                <div className="onboarding__feature-icon" aria-hidden="true">
                  <Camera size={19} />
                </div>
                <span className="onboarding__feature-name">{t('onboarding.featureCapture')}</span>
                <span className="onboarding__feature-desc">{t('onboarding.featureCaptureDesc')}</span>
              </div>
              <div className="onboarding__feature-card">
                <div className="onboarding__feature-icon" aria-hidden="true">
                  <ClipboardList size={19} />
                </div>
                <span className="onboarding__feature-name">{t('nav.clipboard')}</span>
                <span className="onboarding__feature-desc">{t('navSubtitle.clipboard')}</span>
              </div>
              <div className="onboarding__feature-card">
                <div className="onboarding__feature-icon" aria-hidden="true">
                  <Mouse size={19} />
                </div>
                <span className="onboarding__feature-name">{t('onboarding.featureGesture')}</span>
                <span className="onboarding__feature-desc">{t('onboarding.featureGestureDesc')}</span>
              </div>
            </div>
          </div>

          {/* ── Step 1: 使用原则与开始使用 ────────────────────────────────── */}
          <div className={getStepClass(1)} aria-hidden={step !== 1} inert={step !== 1}>
            <div className="onboarding__complete-icon" aria-hidden="true">
              <Sparkles size={34} />
            </div>
            <h2
              id="onboarding-step-1-title"
              ref={(node) => { titleRefs.current[1] = node; }}
              tabIndex={-1}
              className="onboarding__title"
            >
              {t('onboarding.completeTitle')}
            </h2>
            <p className="onboarding__subtitle">{t('onboarding.completeSubtitle')}</p>
            <div className="onboarding__complete-tips">
              <div className="onboarding__complete-tip">
                <Layers size={15} className="onboarding__complete-tip-icon" aria-hidden="true" />
                <span>{t('onboarding.completeTipModules')}</span>
              </div>
              <div className="onboarding__complete-tip">
                <Keyboard size={15} className="onboarding__complete-tip-icon" aria-hidden="true" />
                <span>{t('onboarding.shortcutsSubtitle')}</span>
              </div>
              <div className="onboarding__complete-tip">
                <ShieldCheck size={15} className="onboarding__complete-tip-icon" aria-hidden="true" />
                <span>{t('general.privacyGuaranteeBanner')}</span>
              </div>
              <div className="onboarding__complete-tip">
                <RefreshCw size={15} className="onboarding__complete-tip-icon" aria-hidden="true" />
                <span>{t('general.checkUpdatesDesc')}</span>
              </div>
            </div>
          </div>
        </div>

        {/* ── 底部导航 ─────────────────────────────────────────── */}
        <div className="onboarding__footer">
          <div className="onboarding__dots">
            {Array.from({ length: TOTAL_STEPS }).map((_, i) => (
              <button
                key={i}
                className={`onboarding__dot ${i === step ? 'onboarding__dot--active' : ''}`}
                onClick={() => setStep(i)}
                aria-label={t('onboarding.stepLabel', { current: i + 1, total: TOTAL_STEPS })}
                aria-current={i === step ? 'step' : undefined}
              />
            ))}
          </div>
          <div className="onboarding__actions">
            {step > 0 && (
              <Button variant="ghost" size="sm" onClick={prev}>
                <ChevronLeft size={16} />
                {t('onboarding.prev')}
              </Button>
            )}
            {step < TOTAL_STEPS - 1 ? (
              <Button variant="primary" size="sm" onClick={next}>
                {t('onboarding.next')}
                <ChevronRight size={16} />
              </Button>
            ) : (
              <Button variant="primary" onClick={onComplete}>
                <Check size={16} />
                {t('onboarding.startButton')}
              </Button>
            )}
          </div>
        </div>
      </div>
    </div>
  );
};
