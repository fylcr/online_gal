<script setup lang="ts">
import { useData, withBase } from 'vitepress';
import DefaultTheme from 'vitepress/theme';
import logo from '../../../app/src/assets/logo.webp';

const { theme, page, frontmatter } = useData();
</script>

<template>
  <div v-if="page.relativePath === 'index.md'" class="docs-home">
    <nav class="site-nav" aria-label="文档导航">
      <div class="site-nav-inner">
        <a class="site-brand" :href="withBase('/')" aria-label="online gal 文档首页">
          <img class="site-brand-icon" :src="logo" alt="" width="48" height="48" />
          <span class="site-brand-name">online <span>gal</span></span>
        </a>
        <div class="site-nav-links">
          <a :href="withBase('/guide/')">使用指南</a>
          <a :href="withBase('/plugins/')">插件系统</a>
          <a href="/" target="_self">返回主站</a>
        </div>
      </div>
    </nav>

    <main class="site-main hero">
      <div class="hero-copy">
        <h1>online <span>gal</span></h1>
        <p class="headline">{{ frontmatter.hero.text }}</p>
        <p class="tagline">{{ frontmatter.hero.tagline }}</p>
        <a class="action" :href="withBase(frontmatter.hero.action.link)">
          {{ frontmatter.hero.action.text }}
          <svg aria-hidden="true" viewBox="0 0 24 24" width="20" height="20" fill="none" stroke="currentColor" stroke-width="1.75">
            <path d="M2 12h19m-8-8 8 8-8 8" />
          </svg>
        </a>
      </div>
      <img class="hero-image" :src="withBase(frontmatter.hero.image)" alt="" width="720" height="460" />
    </main>

    <footer data-site-footer class="site-footer">
      <div class="site-footer-text">{{ theme.footer.message }}</div>
    </footer>
  </div>

  <DefaultTheme.Layout v-else>
    <template #nav-bar-title-before>
      <img class="logo" :src="logo" alt="" />
    </template>
  </DefaultTheme.Layout>
</template>

<style scoped src="./style.css"></style>
