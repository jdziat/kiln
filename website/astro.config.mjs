import { defineConfig, passthroughImageService } from 'astro/config';
import starlight from '@astrojs/starlight';

export default defineConfig({
  site: 'https://jdziat.github.io',
  base: '/amd-gpu-npu-oss',
  outDir: '../public',
  trailingSlash: 'always',
  image: {
    service: passthroughImageService(),
  },
  integrations: [
    starlight({
      title: 'amdoss',
      description: 'Zero-dependency C11 runtime, standalone GPU/NPU compiler toolchain, and kernel driver suite for AMD GPUs and XDNA NPUs on Linux.',
      logo: {
        src: './assets/mark.svg',
        alt: 'amdoss',
      },
      favicon: '/assets/favicon.svg',
      social: [
        {
          icon: 'github',
          label: 'GitHub',
          href: 'https://github.com/jdziat/amd-gpu-npu-oss',
        },
      ],
      editLink: {
        baseUrl: 'https://github.com/jdziat/amd-gpu-npu-oss/blob/main/',
      },
      components: {
        PageTitle: './src/components/PageTitle.astro',
      },
      customCss: ['./src/styles/amdoss.css'],
      expressiveCode: {
        themes: ['github-dark-default', 'github-light-default'],
        styleOverrides: {
          borderRadius: '0.625rem',
          codeFontFamily: "'Geist Mono Variable', ui-monospace, SFMono-Regular, Menlo, monospace",
          codeFontSize: '0.84375rem',
          codeLineHeight: '1.6',
          uiFontFamily: "'Geist Variable', ui-sans-serif, system-ui, sans-serif",
          frames: {
            shadowColor: 'transparent',
          },
        },
      },
      head: [
        {
          tag: 'meta',
          attrs: {
            property: 'og:type',
            content: 'website',
          },
        },
        {
          tag: 'meta',
          attrs: {
            property: 'og:image',
            content: 'https://jdziat.github.io/amd-gpu-npu-oss/assets/social.png',
          },
        },
        {
          tag: 'meta',
          attrs: {
            name: 'twitter:card',
            content: 'summary_large_image',
          },
        },
      ],
      sidebar: [
        {
          label: 'Start here',
          items: [
            { label: 'Getting started', slug: 'docs/getting-started' },
            { label: 'Architecture overview', slug: 'docs/architecture' },
            { label: 'Benchmarks', slug: 'docs/benchmarks' },
          ],
        },
        {
          label: 'Runtime & APIs',
          items: [
            { label: 'Runtime & Graph API (C11)', slug: 'docs/runtime-api' },
            { label: 'CDNA3 Training & Collectives', slug: 'docs/training-primitives' },
            { label: 'CLI reference', slug: 'docs/cli-reference' },
            { label: 'Python bindings', slug: 'docs/python-bindings' },
          ],
        },
        {
          label: 'Toolchains & Drivers',
          items: [
            { label: 'Kernel toolchain (GFX11, CDNA3 & AIE2P)', slug: 'docs/kernel-toolchain' },
            { label: 'Kernel drivers', slug: 'docs/drivers' },
            { label: 'Vendored UAPI headers', slug: 'docs/vendored-uapi' },
          ],
        },
        {
          label: 'Validation & Project',
          items: [
            { label: 'Hardware validation', slug: 'docs/hardware-validation' },
            { label: 'Security policy', slug: 'docs/security' },
            { label: 'Contributing', slug: 'docs/contributing' },
          ],
        },
      ],
    }),
  ],
});
