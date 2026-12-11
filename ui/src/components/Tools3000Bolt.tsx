import type { FC, SVGAttributes } from 'react';

export interface LogoGlyphProps extends SVGAttributes<SVGSVGElement> {
  size?: number;
  className?: string;
  fill?: string;
  colorVariant?: boolean;
  themeAdaptive?: boolean;
}

/**
 * LogoGlyph — EisbarTools 极简几何北极熊 (Eisbär Geometric Crest) 高精度矢量标识
 *
 * 1. 对称折面北极熊正面徽章造型，极简克制、在 16px 小尺寸下依然锐利易辨。
 * 2. colorVariant 模式采用极地冰蓝渐变方底 (#38BDF8 -> #2563EB -> #172554) + 霜白多面体北极熊。
 * 3. 单色 / themeAdaptive 模式采用纯色剪影 + 镂空眼鼻，完美融入明暗主题。
 */
export const LogoGlyph: FC<LogoGlyphProps> = ({
  size = 24,
  className = '',
  fill = 'currentColor',
  colorVariant = false,
  themeAdaptive = false,
  style,
  ...props
}) => {
  const isColor = colorVariant || fill === 'none';
  const computedClass = [
    'logo-glyph',
    themeAdaptive ? 'logo-glyph--theme-adaptive' : '',
    className,
  ]
    .filter(Boolean)
    .join(' ');

  if (isColor) {
    return (
      <svg
        xmlns="http://www.w3.org/2000/svg"
        viewBox="0 0 64 64"
        width={size}
        height={size}
        className={computedClass}
        data-theme-adaptive={themeAdaptive ? 'true' : undefined}
        style={{ display: 'inline-block', flexShrink: 0, verticalAlign: 'middle', ...style }}
        fill="none"
        aria-hidden="true"
        {...props}
      >
        <defs>
          <linearGradient id="eisbar-bg-grad" x1="4" y1="4" x2="60" y2="60" gradientUnits="userSpaceOnUse">
            <stop offset="0%" stopColor="#38BDF8" />
            <stop offset="52%" stopColor="#2563EB" />
            <stop offset="100%" stopColor="#172554" />
          </linearGradient>
        </defs>
        <rect x="2.5" y="2.5" width="59" height="59" rx="14.5" fill="url(#eisbar-bg-grad)" />
        <rect x="3.2" y="3.2" width="57.6" height="57.6" rx="13.8" stroke="#E0F2FE" strokeOpacity="0.35" strokeWidth="1.2" />
        {/* 双耳 */}
        <circle cx="17.5" cy="19.5" r="6.6" fill="#EBF6FF" />
        <circle cx="17.5" cy="19.5" r="3.3" fill="#93C5FD" />
        <circle cx="46.5" cy="19.5" r="6.6" fill="#EBF6FF" />
        <circle cx="46.5" cy="19.5" r="3.3" fill="#93C5FD" />
        {/* 几何熊头折面 */}
        <polygon points="15,23 24,16 40,16 49,23 52,36 44,49 32,53 20,49 12,36" fill="#F8FCFF" />
        <polygon points="32,16 40,16 49,23 52,36 44,49 32,53" fill="#DBEEFE" />
        <polygon points="12,36 24,41 32,53 20,49" fill="#CBE5FD" />
        <polygon points="52,36 40,41 32,53 44,49" fill="#B3D7FC" />
        {/* 立体鼻吻 */}
        <polygon points="24,34 32,31 40,34 41,44 32,49 23,44" fill="#FFFFFF" />
        {/* 双眸与鼻尖 */}
        <circle cx="22.5" cy="31.5" r="2.6" fill="#0F172A" />
        <circle cx="41.5" cy="31.5" r="2.6" fill="#0F172A" />
        <polygon points="27.2,37 36.8,37 32,43.2" fill="#0F172A" />
      </svg>
    );
  }

  return (
    <svg
      xmlns="http://www.w3.org/2000/svg"
      viewBox="0 0 64 64"
      width={size}
      height={size}
      className={computedClass}
      data-theme-adaptive={themeAdaptive ? 'true' : undefined}
      style={{ display: 'inline-block', flexShrink: 0, verticalAlign: 'middle', ...style }}
      fill="none"
      aria-hidden="true"
      {...props}
    >
      <path
        fillRule="evenodd"
        clipRule="evenodd"
        d="M15 7.1A8.4 8.4 0 1 0 15 23.9A8.4 8.4 0 1 0 15 7.1ZM49 7.1A8.4 8.4 0 1 0 49 23.9A8.4 8.4 0 1 0 49 7.1ZM10 22L22 12H42L54 22L57 38L47 54L32 59L17 54L7 38L10 22ZM21.5 28.2A3.8 3.8 0 1 0 21.5 35.8A3.8 3.8 0 1 0 21.5 28.2ZM42.5 28.2A3.8 3.8 0 1 0 42.5 35.8A3.8 3.8 0 1 0 42.5 28.2ZM25.5 39.5H38.5L32 48L25.5 39.5Z"
        fill={fill}
      />
    </svg>
  );
};

/** 别名导出 */
export const EisbarLogo: FC<LogoGlyphProps> = LogoGlyph;
export const Tools3000Logo: FC<LogoGlyphProps> = LogoGlyph;
export const TRibbonLogo: FC<LogoGlyphProps> = LogoGlyph;
export const Tools3000Bolt: FC<LogoGlyphProps> = LogoGlyph;
