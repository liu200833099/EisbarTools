import { wrenchPath } from './wrench.generated';
import type { FC, SVGAttributes } from 'react';

export interface LogoGlyphProps extends SVGAttributes<SVGSVGElement> {
  size?: number;
  className?: string;
  fill?: string;
  colorVariant?: boolean;
  themeAdaptive?: boolean;
}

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

  return (
    <svg
      xmlns="http://www.w3.org/2000/svg"
      viewBox="0 0 100 100"
      width={size}
      height={size}
      className={computedClass}
      data-theme-adaptive={themeAdaptive ? 'true' : undefined}
      style={{ display: 'inline-block', flexShrink: 0, verticalAlign: 'middle', ...style }}
      aria-hidden="true"
      {...props}
    >
      {isColor ? (
        <image href="./logo.svg" width="100" height="100" />
      ) : (
        <>
          <g transform="translate(-35 -32) scale(1.5)" fill={fill}>
            <rect x="30" y="26" width="12" height="48" rx="3" />
            <rect x="30" y="26" width="40" height="12" rx="3" />
            <rect x="30" y="44" width="32" height="10" rx="3" />
            <rect x="30" y="62" width="40" height="12" rx="3" />
          </g>
          <path fill={fill} fillRule="evenodd" transform="translate(79 78) scale(1.32) translate(-79 -82)" d={wrenchPath} />
        </>
      )}
    </svg>
  );
};

/** 别名导出 */
export const EisbarLogo: FC<LogoGlyphProps> = LogoGlyph;
export const Tools3000Logo: FC<LogoGlyphProps> = LogoGlyph;
export const TRibbonLogo: FC<LogoGlyphProps> = LogoGlyph;
export const Tools3000Bolt: FC<LogoGlyphProps> = LogoGlyph;
