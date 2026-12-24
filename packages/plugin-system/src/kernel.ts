import type { PluginManifest } from '@online-gal/plugin-host';

import { CloudflareAccount, CLOUDFLARE } from './account/cloudflare.js';
import { validCfEntry } from './account/private-cf-relay.js';
import { Vault, type VaultStore } from './account/vault.js';
import { parseBundle, verifyBundle, type TrustPolicy } from './attest.js';
import { KernelError } from './errors.js';
import { PACKAGE_FILE, contentTypeOf, encodePath, parsePackage, parsePluginJson, type PluginPackage } from './format.js';
import {
  OFFICIAL_ID_PREFIX,
  formatSource,
  githubBase,
  parseSource,
  type PluginSource,
} from './sources.js';
import { PREVIEW_CHANNELS, defaultManagerChannel, isPrerelease, isReleaseChannel, parseRegistry, registryEntry, type Registry, type RegistryEntry, type ReleaseChannel } from './registry.js';
import type { TrustRecord } from './trust-dns.js';

/**
 * The plugin system kernel: the part of the Service Worker that owns installed
 * plugins and answers the page's requests.
 *
 * Once the Service Worker controls the origin, every same-origin request goes
 * through `route` and `respond`:
 *
 *   浏览器 → 插件系统 → 当前管理器的文件（本地） → 插件系统 → 浏览器
 *
 * The server is only consulted when a plugin is installed or updated (the
 * official registry, or a GitHub tag). Which manager answers is local state, so
 * switching to a third-party manager changes what the page is without the
 * server knowing.
 *
 * Everything the kernel touches comes in through `KernelOptions`, so the same
 * code runs in the Service Worker and in Node tests.
 */
export interface KernelOptions {
  /** Origin the kernel serves, e.g. `https://online-gal.pages.dev`. */
  readonly origin: string;
  readonly caches: CacheStorage;
  readonly fetch: (input: string, init?: RequestInit) => Promise<Response>;
  /** Official plugin installed and activated when no manager is usable. */
  readonly defaultManager: string;
  readonly kernelVersion: string;
  /** Base of raw GitHub content; overridable for tests. */
  readonly githubRaw?: string;
  readonly now?: () => number;
  /** Minimum time between automatic official update checks. */
  readonly updateIntervalMs?: number;
  /** Parallel file downloads per install. */
  readonly concurrency?: number;
  /** Whether any page is open; fallback used when window IDs are unavailable. */
  readonly pagesOpen?: () => Promise<boolean>;
  /** IDs of open same-origin windows; used to keep old generations only while a window still occupies them. */
  readonly windowClients?: () => Promise<readonly string[]>;
  /** Tells open pages about changes (installed, updated, removed). */
  readonly notify?: (message: KernelNotice) => void;
  /**
   * Fetches the DNS trust record (design.md K16). Without it attestation is not enforced; with it,
   * an `attestation-unavailable` failure puts the kernel in restricted mode (K17).
   */
  readonly fetchTrustRecord?: () => Promise<TrustRecord>;
  /** Explicit test/development opt-in; the production worker never sets this. */
  readonly allowUnsignedPreviews?: boolean;
  /**
   * Where account credentials are sealed (openspec cf-account-admin design.md A4). Without it the
   * account API answers `account-unavailable`.
   */
  readonly vault?: VaultStore;
  /** The URL of a fetch event's client, used to tell who is asking for the account (design.md A3). */
  readonly clientUrl?: (clientId: string) => Promise<string | undefined>;
  /** The site's public host, compared instead of `localhost` by the site-admin check (design.md A6). */
  readonly siteHost?: string;
  readonly log?: (message: string, error?: unknown) => void;
}

export type KernelNotice =
  | { readonly type: 'plugin-installed'; readonly id: string; readonly version: string; readonly updated: boolean }
  | { readonly type: 'plugin-removed'; readonly id: string }
  | { readonly type: 'manager-changed'; readonly id: string };

export const DEFAULT_GITHUB_RAW = 'https://raw.githubusercontent.com/';
export const DEFAULT_UPDATE_INTERVAL_MS = 6 * 60 * 60 * 1000;
export const STATE_FORMAT = 1;
export const REGISTRY_FORMAT = 1;

const STATE_CACHE = 'og-kernel';
const PLUGIN_CACHE_PREFIX = 'og-plugin:';
/** Unreferenced plugin caches younger than this may belong to an install in flight. */
const ORPHAN_GRACE_MS = 60 * 60 * 1000;
/** How long a fetched DNS trust record is reused; design.md K16 caps it at one hour. */
const TRUST_CACHE_MS = 60 * 60 * 1000;

/** Headers on everything the kernel serves: the engines need cross-origin isolation. */
const ISOLATION_HEADERS: ReadonlyArray<readonly [string, string]> = [
  ['Cross-Origin-Opener-Policy', 'same-origin'],
  ['Cross-Origin-Embedder-Policy', 'credentialless'],
  ['X-Content-Type-Options', 'nosniff'],
];

/** A file left out of the install download; fetched, verified and stored when first requested. */
interface LazyFile {
  readonly path: string;
  readonly size: number;
  readonly sha256: string;
}

interface Generation {
  readonly cache: string;
  /** Every file of the plugin, eager and lazy alike (path lookups use this list). */
  readonly files: readonly string[];
  /** The files in `files` that are fetched on demand; absent when everything was downloaded at install. */
  readonly lazy?: readonly LazyFile[];
  /** Where lazy files are fetched from, ending in `/`; set whenever `lazy` is. */
  readonly base?: string;
}

/** One installed plugin, as persisted. */
export interface InstalledPlugin extends Generation {
  readonly manifest: PluginManifest;
  /** `official:<id>` or `github:<owner>/<repo>@<tag>`. */
  readonly source: string;
  /** Absent on legacy stable installs and third-party plugins. */
  readonly channel?: ReleaseChannel;
  /** Old explicit previews have no flag and remain pinned; old stable installs follow the default. */
  readonly channelPinned?: boolean;
  /** SHA-256 of the content manifest bytes (mf-manifest.json in format 2, plugin.json in format 1). */
  readonly digest: string;
  readonly bytes: number;
  readonly installedAt: number;
  /**
   * Whether the package's provenance was checked against the DNS trust record (design.md K17):
   * `verified`, `unverified` (installed while DNS was unreachable) or `revoked`. Absent when
   * attestation was not enforced at install time.
   */
  readonly attestation?: AttestationStatus;
  /**
   * The generation this one replaced, kept while pages are open so a page
   * loaded before an update can still fetch the files it references.
   */
  readonly previous?: Generation;
  /** Older retired generations retained for still-open pages, newest first. */
  readonly retired?: readonly Generation[];
}

/** What a live window was served on its last navigation: plugin id to cache generation. */
interface ClientLease {
  readonly plugins: Readonly<Record<string, string>>;
}

interface KernelState {
  readonly format: typeof STATE_FORMAT;
  readonly activeManager: string | null;
  readonly lastUpdateCheck: number;
  readonly lastUpdateKernelVersion?: string;
  readonly plugins: Readonly<Record<string, InstalledPlugin>>;
  readonly clientLeases?: Readonly<Record<string, ClientLease>>;
}

const EMPTY_STATE: KernelState = Object.freeze({
  format: STATE_FORMAT,
  activeManager: null,
  lastUpdateCheck: 0,
  plugins: Object.freeze({}),
});

export type AttestationStatus = 'verified' | 'unverified' | 'revoked';

/** How provenance is treated for the current install: not enforced, DNS unreachable, or checked against the record. */
type TrustState =
  | { readonly mode: 'off' }
  | { readonly mode: 'restricted' }
  | { readonly mode: 'verifying'; readonly policy: TrustPolicy };

export type { Registry, RegistryEntry } from './registry.js';

/** Public view of an installed plugin (the `state` API). */
export interface PluginInfo {
  readonly id: string;
  readonly name: string;
  readonly version: string;
  readonly description?: string;
  readonly provenance: PluginManifest['provenance'];
  readonly role?: PluginManifest['role'];
  readonly source: string;
  readonly channel?: ReleaseChannel;
  readonly channelPinned?: boolean;
  readonly bytes: number;
  readonly files: number;
  readonly installedAt: number;
  readonly active: boolean;
  /** See `InstalledPlugin.attestation`. */
  readonly attestation?: AttestationStatus;
}

export interface KernelStatus {
  readonly kernelVersion: string;
  readonly defaultManager: string;
  readonly activeManager: string | null;
  readonly lastUpdateCheck: number;
  readonly plugins: readonly PluginInfo[];
}

export interface UpdateReport {
  readonly updated: readonly string[];
  readonly failed: ReadonlyArray<{ readonly id: string; readonly code: string; readonly message: string }>;
}

/**
 * The parts of a fetch event's request the kernel reads. A real `Request`
 * satisfies it; tests pass plain objects because `new Request()` refuses
 * `mode: 'navigate'`.
 */
export type KernelRequest = Pick<Request, 'url' | 'method' | 'mode' | 'headers' | 'json'>;

export type Route =
  | { readonly kind: 'manager' }
  | { readonly kind: 'plugin'; readonly id: string; readonly path: string }
  | { readonly kind: 'kernel-page' }
  | { readonly kind: 'api'; readonly name: string }
  /** `/__cf/**`, any method: relayed with the account's token for the official manager only. */
  | { readonly kind: 'cloudflare'; readonly path: string }
  | { readonly kind: 'not-found' };

/**
 * Decides synchronously whether the kernel answers a request (a Service Worker
 * must call `respondWith` before its fetch handler returns). `null` means the
 * request goes to the network untouched.
 */
export function routeRequest(url: URL, method: string, origin: string): Route | null {
  if (url.origin !== origin) return null;
  const path = url.pathname;
  // The kernel script and registry must reach the server for updates; function-only registrations do too.
  // `/__ca/**` is the micro-CA (design.md K18).
  if (
    path === '/sw.js' ||
    path === '/.well-known/online-gal-deployment.json' ||
    path.startsWith('/registry/') ||
    path === '/__ca' ||
    path.startsWith('/__ca/')
  ) return null;
  if (path.startsWith('/__kernel/api/')) return { kind: 'api', name: path.slice('/__kernel/api/'.length) };
  // The Cloudflare relay (openspec cf-account-admin design.md A3): the kernel adds the token.
  if (path === '/__cf' || path.startsWith('/__cf/')) return { kind: 'cloudflare', path: `${path}${url.search}` };
  if (method !== 'GET' && method !== 'HEAD') return null;
  if (path === '/__kernel' || path === '/__kernel/' || path === '/__kernel/index.html') return { kind: 'kernel-page' };
  if (path.startsWith('/__kernel/')) return { kind: 'not-found' };
  if (path === '/__plugins' || path.startsWith('/__plugins/')) {
    const rest = path.slice('/__plugins/'.length);
    const slash = rest.indexOf('/');
    const id = slash < 0 ? rest : rest.slice(0, slash);
    return { kind: 'plugin', id, path: slash < 0 ? '' : rest.slice(slash + 1) };
  }
  return { kind: 'manager' };
}

type Resolution =
  | { readonly file: string }
  | { readonly redirect: string }
  | null;

/**
 * Maps a URL path (still percent-encoded, relative to the plugin root) to one
 * of the plugin's files, the way a static host does: `a/` → `a/index.html`,
 * `a` → redirect to `a/` when only `a/index.html` exists, `a` → `a.html`.
 * Lookups only ever hit the plugin's validated file list, so no URL can name a
 * file outside it.
 */
export function resolvePath(files: ReadonlySet<string>, encoded: string): Resolution | 'bad-path' {
  let rel: string;
  try {
    rel = decodeURIComponent(encoded);
  } catch {
    return 'bad-path';
  }
  if (rel === '' || rel.endsWith('/')) {
    const index = `${rel}index.html`;
    return files.has(index) ? { file: index } : null;
  }
  if (files.has(rel)) return { file: rel };
  if (files.has(`${rel}/index.html`)) return { redirect: `${rel}/` };
  if (files.has(`${rel}.html`)) return { file: `${rel}.html` };
  return null;
}

function fileKey(origin: string, path: string): string {
  return `${origin}/__kernel/file/${encodePath(path)}`;
}

function hex(buffer: ArrayBuffer): string {
  let out = '';
  for (const byte of new Uint8Array(buffer)) out += byte.toString(16).padStart(2, '0');
  return out;
}

async function sha256(bytes: ArrayBuffer): Promise<string> {
  return hex(await crypto.subtle.digest('SHA-256', bytes));
}

function isRecord(value: unknown): value is Record<string, unknown> {
  return typeof value === 'object' && value !== null && !Array.isArray(value);
}

function errorCode(error: unknown): string {
  if (isRecord(error) && typeof error.code === 'string') return error.code;
  return 'internal';
}

function errorMessage(error: unknown): string {
  return error instanceof Error ? error.message : String(error);
}

const STATUS_BY_CODE: Readonly<Record<string, number>> = {
  'request-invalid': 400,
  'source-invalid': 400,
  'manifest-invalid': 422,
  'api-version-mismatch': 422,
  'package-invalid': 422,
  'registry-invalid': 502,
  'provenance-mismatch': 422,
  'reserved-id': 422,
  'source-conflict': 409,
  'not-a-manager': 422,
  'too-large': 413,
  'not-in-registry': 404,
  'not-installed': 404,
  'manager-in-use': 409,
  'fetch-failed': 502,
  'integrity-failed': 502,
  'storage-missing': 503,
  'attestation-invalid': 422,
  'attestation-unavailable': 503,
  'account-forbidden': 403,
  'account-signed-out': 401,
  'entry-required': 403,
  'entry-invalid': 404,
  'not-admin': 403,
  'proof-invalid': 403,
  'temporarily-unavailable': 503,
  'account-unavailable': 503,
  'account-failed': 502,
};

function json(status: number, body: unknown): Response {
  const headers = new Headers({ 'content-type': 'application/json', 'cache-control': 'no-store' });
  for (const [name, value] of ISOLATION_HEADERS) headers.set(name, value);
  return new Response(JSON.stringify(body), { status, headers });
}

function errorResponse(error: unknown): Response {
  const code = errorCode(error);
  return json(STATUS_BY_CODE[code] ?? 500, { ok: false, error: { code, message: errorMessage(error) } });
}

function html(status: number, body: string): Response {
  const headers = new Headers({ 'content-type': 'text/html; charset=utf-8', 'cache-control': 'no-store' });
  for (const [name, value] of ISOLATION_HEADERS) headers.set(name, value);
  return new Response(body, { status, headers });
}

function text(status: number, body: string): Response {
  const headers = new Headers({ 'content-type': 'text/plain; charset=utf-8', 'cache-control': 'no-store' });
  for (const [name, value] of ISOLATION_HEADERS) headers.set(name, value);
  return new Response(body, { status, headers });
}

/** Parses a single `bytes=` range; `null` = serve everything, `'unsatisfiable'` = 416. */
function parseRange(header: string | null, size: number): { start: number; end: number } | null | 'unsatisfiable' {
  if (header === null) return null;
  const match = /^bytes=(\d*)-(\d*)$/.exec(header.trim());
  // Multiple ranges or other units: a full 200 response is a valid answer.
  if (match === null) return null;
  const [, rawStart = '', rawEnd = ''] = match;
  if (rawStart === '' && rawEnd === '') return 'unsatisfiable';
  if (rawStart === '') {
    const suffix = Number(rawEnd);
    if (suffix === 0 || size === 0) return 'unsatisfiable';
    return { start: Math.max(0, size - suffix), end: size - 1 };
  }
  const start = Number(rawStart);
  const end = rawEnd === '' ? size - 1 : Math.min(Number(rawEnd), size - 1);
  if (start >= size || end < start) return 'unsatisfiable';
  return { start, end };
}

export class Kernel {
  private readonly origin: string;
  private readonly githubRaw: string;
  private readonly now: () => number;
  private readonly updateInterval: number;
  private readonly concurrency: number;

  private loaded: Promise<KernelState> | null = null;
  private current: KernelState = EMPTY_STATE;
  private queue: Promise<unknown> = Promise.resolve();
  private readonly fileSets = new WeakMap<Generation, ReadonlySet<string>>();
  private readonly lazyMaps = new WeakMap<Generation, ReadonlyMap<string, LazyFile>>();
  /** Lazy downloads in flight, so concurrent requests for one file share one fetch. */
  private readonly lazyInflight = new Map<string, Promise<void>>();
  private readonly openCaches = new Map<string, Promise<Cache>>();
  private autoUpdate: Promise<void> | null = null;
  /** The last DNS trust record, kept in memory only for now. */
  private trustCache: { readonly policy: TrustPolicy; readonly at: number } | null = null;
  private cloudflareAccount: CloudflareAccount | undefined;

  constructor(private readonly options: KernelOptions) {
    this.origin = options.origin.replace(/\/$/, '');
    this.githubRaw = options.githubRaw ?? DEFAULT_GITHUB_RAW;
    this.now = options.now ?? Date.now;
    this.updateInterval = options.updateIntervalMs ?? DEFAULT_UPDATE_INTERVAL_MS;
    this.concurrency = Math.max(1, options.concurrency ?? 6);
  }

  // ---------------------------------------------------------------- state

  private async state(): Promise<KernelState> {
    this.loaded ??= this.load();
    return this.loaded;
  }

  private stateKey(): string {
    return `${this.origin}/__kernel/state.json`;
  }

  private async load(): Promise<KernelState> {
    let state = EMPTY_STATE;
    try {
      const cache = await this.options.caches.open(STATE_CACHE);
      const stored = await cache.match(this.stateKey());
      if (stored !== undefined) {
        const value: unknown = await stored.json();
        if (isRecord(value) && value.format === STATE_FORMAT && isRecord(value.plugins)) {
          state = value as unknown as KernelState;
        } else {
          this.options.log?.('kernel state has an unknown format; starting empty');
        }
      }
    } catch (error) {
      this.options.log?.('kernel state could not be read; starting empty', error);
    }
    this.current = state;
    // Not awaited: `load` can run inside a queued mutation, and cleanup queues behind it.
    void this.collectGarbage().catch((error: unknown) => this.options.log?.('cache cleanup failed', error));
    return state;
  }

  /** Persists first, then swaps: a failed write leaves the old state in force. */
  private async commit(next: KernelState): Promise<void> {
    const cache = await this.options.caches.open(STATE_CACHE);
    await cache.put(
      this.stateKey(),
      new Response(JSON.stringify(next), { headers: { 'content-type': 'application/json' } }),
    );
    this.current = next;
    this.loaded = Promise.resolve(next);
  }

  /** Mutations run one at a time; reads see the last committed state. */
  private exclusive<T>(task: () => Promise<T>): Promise<T> {
    const run = this.queue.then(task, task);
    this.queue = run.catch(() => undefined);
    return run;
  }

  // ---------------------------------------------------------------- status

  async status(): Promise<KernelStatus> {
    const state = await this.state();
    return {
      kernelVersion: this.options.kernelVersion,
      defaultManager: this.options.defaultManager,
      activeManager: state.activeManager,
      lastUpdateCheck: state.lastUpdateCheck,
      plugins: Object.values(state.plugins)
        .map((plugin) => this.info(plugin, state))
        .sort((a, b) => a.id.localeCompare(b.id)),
    };
  }

  private info(plugin: InstalledPlugin, state: KernelState): PluginInfo {
    const { manifest } = plugin;
    return {
      id: manifest.id,
      name: manifest.name,
      version: manifest.version,
      ...(manifest.description === undefined ? {} : { description: manifest.description }),
      provenance: manifest.provenance,
      ...(manifest.role === undefined ? {} : { role: manifest.role }),
      source: plugin.source,
      ...(plugin.channel === undefined ? {} : { channel: plugin.channel, channelPinned: this.channelPinned(plugin) }),
      bytes: plugin.bytes,
      files: plugin.files.length,
      installedAt: plugin.installedAt,
      active: state.activeManager === manifest.id,
      ...(plugin.attestation === undefined ? {} : { attestation: plugin.attestation }),
    };
  }

  // ---------------------------------------------------------------- registry

  async registry(): Promise<Registry> {
    const url = `${this.origin}/registry/index.json`;
    const bytes = await this.fetchBytes(url, { cache: 'no-store' });
    let value: unknown;
    try {
      value = JSON.parse(new TextDecoder().decode(bytes));
    } catch {
      throw new KernelError('registry-invalid', 'the official registry is not valid JSON');
    }
    return parseRegistry(value);
  }

  // ---------------------------------------------------------------- install

  /**
   * Installs (or updates to) what `ref` points at. The previous version keeps
   * serving until the new one is fully downloaded and verified; a failure at
   * any point leaves the installed state exactly as it was.
   */
  install(ref: string, options: { readonly activate?: boolean; readonly channel?: ReleaseChannel } = {}): Promise<PluginInfo> {
    const source = parseSource(ref);
    return this.exclusive(async () => {
      if (options.channel !== undefined && (source.kind !== 'official' || !isReleaseChannel(options.channel))) {
        throw new KernelError('source-invalid', 'release channels are only available for official plugins');
      }
      let channel = options.channel;
      let registry: Registry | null = null;
      let pinned = channel !== undefined;
      if (channel === undefined && source.kind === 'official' && source.id === this.options.defaultManager) {
        registry = await this.registry();
        channel = this.requireDefaultChannel(registry);
      }
      if (channel === undefined && source.kind === 'official' && source.id === 'online-gal.diagnostics') {
        // Compatibility with the locked Alpha manager, whose diagnostics client predates channels.
        const state = await this.state();
        const active = state.activeManager === null ? undefined : state.plugins[state.activeManager];
        if (active?.manifest.id === this.options.defaultManager && active.channel === 'alpha') {
          channel = active.channel;
          pinned = true;
        }
      }
      const plugin = await this.installLocked(source, options.activate === true, registry, channel, pinned);
      return this.info(plugin, await this.state());
    });
  }

  private async installLocked(
    source: PluginSource,
    activate: boolean,
    knownRegistry: Registry | null,
    channel: ReleaseChannel = 'stable',
    pinned = false,
  ): Promise<InstalledPlugin> {
    // Third-party code is installed only with a checked provenance; with DNS unreachable there is none,
    // so only packages the official site distributes go through (design.md K17). Nothing is downloaded.
    const trust = await this.trustState();
    if (trust.mode === 'restricted' && source.kind !== 'official') {
      throw new KernelError('attestation-unavailable', 'the DNS trust record is unreachable, so only plugins distributed by this site can be installed for now');
    }
    let base: string;
    let expected: RegistryEntry | null = null;
    if (source.kind === 'official') {
      const registry = knownRegistry ?? (await this.registry());
      const entry = registryEntry(registry, source.id, channel);
      if (entry === undefined || (channel === 'stable' && isPrerelease(entry.version))) {
        throw new KernelError('not-in-registry', `the ${channel} registry has no eligible plugin "${source.id}"`, source.id);
      }
      expected = entry;
      base = `${this.origin}/registry/${entry.path}`;
    } else {
      base = githubBase(source, this.githubRaw);
    }

    // Fetch and parse the entry point (plugin.json). Format 2 splits the
    // package: plugin.json only points at mf-manifest.json (and optionally a
    // bundle). Format 1 inlines everything (GitHub only).
    const envelopeBytes = await this.fetchBytes(`${base}${PACKAGE_FILE}`, { cache: 'no-store' });
    let raw: unknown;
    try {
      raw = JSON.parse(new TextDecoder().decode(envelopeBytes));
    } catch {
      throw new KernelError('package-invalid', `${PACKAGE_FILE} is not valid JSON`);
    }
    const parsed = parsePluginJson(raw);

    let pkg: PluginPackage;
    let digest: string;
    let manifestBytes = envelopeBytes;
    let bundlePath: string | undefined;
    if (parsed.kind === 'envelope') {
      manifestBytes = await this.fetchBytes(`${base}${encodePath(parsed.envelope.manifest)}`, { cache: 'no-store' });
      digest = await sha256(manifestBytes);
      if (expected !== null && digest !== expected.digest) {
        throw new KernelError(
          'integrity-failed',
          `${parsed.envelope.manifest} does not match the registry digest`,
          source.kind === 'official' ? source.id : null,
        );
      }
      let manifestRaw: unknown;
      try {
        manifestRaw = JSON.parse(new TextDecoder().decode(manifestBytes));
      } catch {
        throw new KernelError('package-invalid', `${parsed.envelope.manifest} is not valid JSON`);
      }
      pkg = parsePackage(manifestRaw);
      bundlePath = parsed.envelope.bundle;
    } else {
      if (source.kind === 'official') {
        throw new KernelError(
          'package-invalid',
          'official packages must use format 2 (split plugin.json + mf-manifest.json)',
          source.id,
        );
      }
      pkg = parsed.pkg;
      digest = await sha256(envelopeBytes);
    }

    const { manifest } = pkg;
    this.checkProvenance(source, pkg, expected);
    const attestation = await this.verifyAttestation(source, trust, base, bundlePath, manifestBytes, manifest.id);
    if (channel !== 'stable' && attestation !== 'verified' && !(trust.mode === 'off' && this.options.allowUnsignedPreviews === true)) {
      throw new KernelError('attestation-unavailable', 'a preview release requires verified attestation', manifest.id);
    }
    const selection = source.kind === 'official' ? { channel, channelPinned: pinned } : {};
    if ((activate || (source.kind === 'official' && source.id === this.options.defaultManager)) && manifest.role !== 'manager') {
      throw new KernelError('not-a-manager', `"${manifest.id}" is not a manager`, manifest.id);
    }

    const state = await this.state();
    const existing = state.plugins[manifest.id];
    if (existing !== undefined && !sameOrigin(parseSource(existing.source), source)) {
      throw new KernelError(
        'source-conflict',
        `"${manifest.id}" is already installed from ${existing.source}; uninstall it before installing it from ${formatSource(source)}`,
        manifest.id,
      );
    }

    if (existing !== undefined && existing.digest === digest && (await this.intact(existing))) {
      // Same package already in place: nothing to download.
      // Same digest: a verified result may upgrade an unverified install, but never the other way round.
      const unchanged: InstalledPlugin = {
        ...existing, ...selection, source: formatSource(source),
        ...(existing.lazy === undefined ? {} : { base }),
        ...(attestation === 'verified' ? { attestation } : {}),
      };
      const next: KernelState = {
        ...state,
        activeManager: activate ? manifest.id : state.activeManager,
        plugins: { ...state.plugins, [manifest.id]: unchanged },
      };
      if (next.activeManager !== state.activeManager || unchanged.source !== existing.source || unchanged.channel !== existing.channel ||
          unchanged.channelPinned !== existing.channelPinned || unchanged.base !== existing.base || unchanged.attestation !== existing.attestation) {
        await this.commit(next);
        if (next.activeManager !== state.activeManager) this.options.notify?.({ type: 'manager-changed', id: manifest.id });
      }
      return unchanged;
    }

    const cache = `${PLUGIN_CACHE_PREFIX}${manifest.id}:${this.now().toString(36)}-${Math.random().toString(36).slice(2, 8)}`;
    let bytes: number;
    try {
      bytes = await this.download(base, pkg, cache);
    } catch (error) {
      await this.dropCache(cache);
      throw error;
    }

    const lazy = lazyOf(pkg);
    const oldGenerations = existing === undefined ? [] : retiredOf(existing);
    const record: InstalledPlugin = {
      manifest,
      source: formatSource(source),
      ...selection,
      digest,
      bytes,
      installedAt: this.now(),
      cache,
      files: pkg.files.map((file) => file.path),
      ...(lazy === null ? {} : { lazy, base }),
      ...(existing === undefined ? {} : {
        previous: generationOf(existing),
        ...(oldGenerations.length === 0 ? {} : { retired: oldGenerations }),
      }),
      ...(attestation === undefined ? {} : { attestation }),
    };
    const next: KernelState = {
      ...state,
      activeManager: activate ? manifest.id : state.activeManager,
      plugins: { ...state.plugins, [manifest.id]: record },
    };
    try {
      await this.commit(next);
    } catch (error) {
      await this.dropCache(cache);
      throw error;
    }
    this.options.notify?.({ type: 'plugin-installed', id: manifest.id, version: manifest.version, updated: existing !== undefined });
    if (activate && state.activeManager !== manifest.id) this.options.notify?.({ type: 'manager-changed', id: manifest.id });
    void this.collectGarbage().catch((error: unknown) => this.options.log?.('cache cleanup failed', error));
    return record;
  }

  private checkProvenance(source: PluginSource, pkg: PluginPackage, entry: RegistryEntry | null): void {
    const { manifest } = pkg;
    if (source.kind === 'official') {
      if (manifest.provenance !== 'official') {
        throw new KernelError('provenance-mismatch', `the official registry served "${manifest.id}" with provenance "${manifest.provenance}"`, manifest.id);
      }
      if (manifest.id !== source.id) {
        throw new KernelError('provenance-mismatch', `asked the registry for "${source.id}" but got "${manifest.id}"`, manifest.id);
      }
      if (entry !== null && manifest.version !== entry.version) {
        throw new KernelError('provenance-mismatch', `the registry lists "${manifest.id}" ${entry.version} but the package is ${manifest.version}`, manifest.id);
      }
      return;
    }
    if (manifest.provenance !== 'third-party') {
      throw new KernelError('provenance-mismatch', `a plugin from GitHub must declare provenance "third-party" (got "${manifest.provenance}")`, manifest.id);
    }
    if (manifest.id.startsWith(OFFICIAL_ID_PREFIX)) {
      throw new KernelError('reserved-id', `plugin ids starting with "${OFFICIAL_ID_PREFIX}" are reserved for official plugins`, manifest.id);
    }
  }

  /**
   * Checks where the package comes from (design.md K15-K17) and returns its attestation status.
   * - `off`: no trust record source is configured, nothing is enforced (the status stays absent).
   * - `restricted`: DNS was unreachable; the official site's packages are installed as `unverified`
   *   (GitHub sources were already refused in `installLocked`, before any download).
   * - `verifying`: an official package must carry a bundle that verifies against the trust record.
   *   GitHub bundles are optional and never raise trust, so they are not checked here.
   */
  private async verifyAttestation(
    source: PluginSource,
    trust: TrustState,
    base: string,
    bundlePath: string | undefined,
    manifestBytes: ArrayBuffer,
    pluginId: string,
  ): Promise<AttestationStatus | undefined> {
    if (trust.mode === 'off') return undefined;
    if (trust.mode === 'restricted') return 'unverified';
    if (source.kind !== 'official') return undefined;
    if (bundlePath === undefined) {
      throw new KernelError('attestation-invalid', `"${pluginId}" is an official package but carries no attestation bundle`, pluginId);
    }
    const bytes = await this.fetchBytes(`${base}${encodePath(bundlePath)}`, { cache: 'no-store' });
    let raw: unknown;
    try {
      raw = JSON.parse(new TextDecoder().decode(bytes));
    } catch {
      throw new KernelError('attestation-invalid', 'plugin.bundle.json is not valid JSON', pluginId);
    }
    await verifyBundle(parseBundle(raw), manifestBytes, trust.policy, pluginId);
    return 'verified';
  }

  /**
   * Decides how provenance is treated right now. A fresh cached record is reused; otherwise the record is
   * fetched, and only an unreachable resolver means restricted mode: a malformed record or resolvers that
   * disagree is a tampering signal and fails the install instead (design.md K16, K17).
   */
  private async trustState(): Promise<TrustState> {
    const fetchRecord = this.options.fetchTrustRecord;
    if (fetchRecord === undefined) return { mode: 'off' };
    const cached = this.trustCache;
    if (cached !== null && this.now() - cached.at < TRUST_CACHE_MS) return { mode: 'verifying', policy: cached.policy };
    try {
      const policy = await fetchRecord();
      this.trustCache = { policy, at: this.now() };
      return { mode: 'verifying', policy };
    } catch (error) {
      if (!(error instanceof KernelError) || error.code !== 'attestation-unavailable') throw error;
      this.trustCache = null;
      return { mode: 'restricted' };
    }
  }

  /** Downloads and verifies every eager file into a fresh cache and returns the byte total; lazy files wait for their first request. */
  private async download(base: string, pkg: PluginPackage, cacheName: string): Promise<number> {
    const cache = await this.options.caches.open(cacheName);
    const files = pkg.files.filter((file) => file.lazy !== true);
    const controller = new AbortController();
    let next = 0;
    let total = 0;
    const worker = async (): Promise<void> => {
      while (!controller.signal.aborted) {
        const file = files[next++];
        if (file === undefined) return;
        await this.fetchInto(cache, base, file, pkg.manifest.id, controller.signal);
        total += file.size;
      }
    };
    const workers = Array.from({ length: Math.min(this.concurrency, files.length) }, () =>
      worker().catch((error: unknown) => {
        controller.abort();
        throw error;
      }),
    );
    const results = await Promise.allSettled(workers);
    const failure = results.find((result): result is PromiseRejectedResult => result.status === 'rejected');
    if (failure !== undefined) throw failure.reason;
    return total;
  }

  /** Fetches one file, checks its size and SHA-256, and only then stores it. */
  private async fetchInto(
    cache: Cache,
    base: string,
    file: { readonly path: string; readonly size: number; readonly sha256: string },
    owner: string | null,
    signal?: AbortSignal,
  ): Promise<void> {
    const url = `${base}${encodePath(file.path)}`;
    const init = signal === undefined ? {} : { signal };
    const matches = async (data: ArrayBuffer) => data.byteLength === file.size && (await sha256(data)) === file.sha256;
    let bytes = await this.fetchBytes(url, init);
    if (!await matches(bytes)) {
      // An edge cache can retain a 200 HTML fallback under an immutable asset URL.
      // Retry official assets once with a distinct cache key, never a weaker check.
      const mismatch = new KernelError('integrity-failed', `file "${file.path}" does not match its size or sha256`, owner);
      if (!base.startsWith(`${this.origin}/registry/p/`) || signal?.aborted) throw mismatch;
      bytes = await this.fetchBytes(`${url}?sha256=${file.sha256}`, { ...init, cache: 'no-store' });
      if (!await matches(bytes)) throw mismatch;
    }
    await cache.put(
      fileKey(this.origin, file.path),
      new Response(bytes, {
        headers: { 'content-type': contentTypeOf(file.path), 'content-length': String(file.size) },
      }),
    );
  }

  private async fetchBytes(url: string, init: RequestInit = {}): Promise<ArrayBuffer> {
    let response: Response;
    try {
      response = await this.options.fetch(url, init);
    } catch (error) {
      if (init.signal?.aborted) throw error;
      throw new KernelError('fetch-failed', `could not fetch ${url}: ${errorMessage(error)}`);
    }
    if (!response.ok) {
      throw new KernelError('fetch-failed', `fetching ${url} returned HTTP ${response.status}`);
    }
    return response.arrayBuffer();
  }

  /** Whether a generation's cache still has its first and last eager file (lazy files may not be fetched yet). */
  private async intact(generation: Generation): Promise<boolean> {
    const cache = await this.cache(generation.cache);
    const lazy = this.lazyFiles(generation);
    const eager = generation.files.filter((path) => !lazy.has(path));
    const first = eager[0];
    const last = eager[eager.length - 1];
    if (first === undefined || last === undefined) return false;
    return (await cache.match(fileKey(this.origin, first))) !== undefined &&
      (await cache.match(fileKey(this.origin, last))) !== undefined;
  }

  // ---------------------------------------------------------------- other mutations

  uninstall(id: string): Promise<void> {
    return this.exclusive(async () => {
      const state = await this.state();
      const plugin = state.plugins[id];
      if (plugin === undefined) throw new KernelError('not-installed', `"${id}" is not installed`, id);
      if (state.activeManager === id) {
        throw new KernelError('manager-in-use', `"${id}" is the active manager; activate another manager first`, id);
      }
      const plugins = { ...state.plugins };
      delete plugins[id];
      await this.commit({
        ...state,
        plugins,
        ...(state.clientLeases === undefined ? {} : { clientLeases: withoutPluginInLeases(state.clientLeases, id) }),
      });
      await this.dropCache(plugin.cache);
      for (const generation of retiredOf(plugin)) await this.dropCache(generation.cache);
      this.options.notify?.({ type: 'plugin-removed', id });
    });
  }

  activate(id: string): Promise<void> {
    return this.exclusive(async () => {
      const state = await this.state();
      const plugin = state.plugins[id];
      if (plugin === undefined) throw new KernelError('not-installed', `"${id}" is not installed`, id);
      if (plugin.manifest.role !== 'manager') {
        throw new KernelError('not-a-manager', `"${id}" is not a manager`, id);
      }
      if (state.activeManager === id) return;
      await this.commit({ ...state, activeManager: id });
      this.options.notify?.({ type: 'manager-changed', id });
    });
  }

  private channelPinned(plugin: InstalledPlugin): boolean {
    return plugin.channelPinned ?? (plugin.channel === 'alpha' || plugin.channel === 'beta');
  }

  private requireDefaultChannel(registry: Registry): ReleaseChannel {
    const id = this.options.defaultManager;
    const channel = defaultManagerChannel(registry, id);
    if (channel === undefined) throw new KernelError('not-in-registry', 'no eligible default manager was published', id);
    return channel;
  }

  private automaticChannel(plugin: InstalledPlugin, registry: Registry): ReleaseChannel | undefined {
    if (plugin.manifest.id === this.options.defaultManager && !this.channelPinned(plugin)) {
      return defaultManagerChannel(registry, plugin.manifest.id);
    }
    return (plugin.channel ?? 'stable') === 'stable' ? 'stable' : undefined;
  }

  private isCurrent(plugin: InstalledPlugin, registry: Registry, channel: ReleaseChannel): boolean {
    const entry = registryEntry(registry, plugin.manifest.id, channel);
    return entry !== undefined && entry.digest === plugin.digest && (plugin.channel ?? 'stable') === channel &&
      (plugin.lazy === undefined || plugin.base === `${this.origin}/registry/${entry.path}`);
  }

  /** Follows the published default or updates a stable install; never upgrades a pinned preview. */
  checkUpdates(): Promise<UpdateReport> {
    return this.exclusive(async () => {
      const registry = await this.registry();
      const report = await this.checkUpdatesLocked(registry);
      await this.recordUpdateCheck();
      return report;
    });
  }

  /** Checks and installs eligible updates using a registry the caller already fetched. */
  private async checkUpdatesLocked(registry: Registry): Promise<UpdateReport> {
    const updated: string[] = [];
    const failed: Array<{ id: string; code: string; message: string }> = [];
    const state = await this.state();
    for (const plugin of Object.values(state.plugins)) {
      const source = parseSource(plugin.source);
      if (source.kind !== 'official') continue;
      const channel = this.automaticChannel(plugin, registry);
      if (channel === undefined) continue;
      const entry = registryEntry(registry, source.id, channel);
      if (entry === undefined || (channel === 'stable' && isPrerelease(entry.version)) || this.isCurrent(plugin, registry, channel)) continue;
      try {
        await this.installLocked(source, false, registry, channel, this.channelPinned(plugin));
        updated.push(source.id);
      } catch (error) {
        failed.push({ id: source.id, code: errorCode(error), message: errorMessage(error) });
      }
    }
    return { updated, failed };
  }

  /** Runs `checkUpdates` when the last check is older than the interval; never throws. */
  maybeCheckUpdates(): Promise<void> {
    if (this.autoUpdate !== null) return this.autoUpdate;
    const run = (async () => {
      const state = await this.state();
      if (state.lastUpdateKernelVersion === this.options.kernelVersion && this.now() - state.lastUpdateCheck < this.updateInterval) return;
      const report = await this.checkUpdates();
      for (const failure of report.failed) this.options.log?.(`update of ${failure.id} failed: ${failure.message}`);
    })()
      .catch((error: unknown) => this.options.log?.('update check failed', error))
      .finally(() => {
        this.autoUpdate = null;
      });
    this.autoUpdate = run;
    return run;
  }

  /**
   * Makes sure a manager can answer navigations: when none is active, installs
   * and activates the default official manager.
   */
  ensureManager(): Promise<void> {
    return this.exclusive(async () => {
      await this.ensureManagerLocked();
    });
  }

  /** Returns true when the registry was already consulted (fresh install), false when a fallback manager was merely activated. */
  private async ensureManagerLocked(): Promise<boolean> {
    const state = await this.state();
    if (state.activeManager !== null && state.plugins[state.activeManager] !== undefined) return true;
    const fallback = Object.values(state.plugins).find((plugin) => plugin.manifest.role === 'manager');
    if (fallback !== undefined) {
      await this.commit({ ...state, activeManager: fallback.manifest.id });
      return false;
    }
    const registry = await this.registry();
    await this.installLocked({ kind: 'official', id: this.options.defaultManager }, true, registry, this.requireDefaultChannel(registry));
    // The registry was just read and the newest version installed, so the first navigation need not check again.
    await this.recordUpdateCheck().catch((error: unknown) => this.options.log?.('could not record the first update check', error));
    return true;
  }

  private async recordUpdateCheck(): Promise<void> {
    await this.commit({ ...(await this.state()), lastUpdateCheck: this.now(), lastUpdateKernelVersion: this.options.kernelVersion });
  }

  /** Re-downloads a plugin whose cached files went missing, from the source it was installed from. */
  private repair(id: string): Promise<void> {
    return this.exclusive(async () => {
      const state = await this.state();
      const plugin = state.plugins[id];
      if (plugin === undefined || (await this.intact(plugin))) return;
      const source = parseSource(plugin.source);
      const registry = source.kind === 'official' ? await this.registry() : null;
      const currentChannel = plugin.channel ?? 'stable';
      const pinned = this.channelPinned(plugin);
      const channel = registry === null ? currentChannel : this.automaticChannel(plugin, registry) ?? (pinned ? currentChannel : undefined);
      if (channel === undefined) return;
      // An evicted cache is not permission to move a pinned preview.
      if (pinned && channel !== 'stable' && registry !== null && registryEntry(registry, id, channel)?.digest !== plugin.digest) return;
      await this.installLocked(source, false, registry, channel, pinned);
    });
  }

  /** Deletes everything the kernel stored. The page unregisters the worker afterwards. */
  reset(): Promise<void> {
    return this.exclusive(async () => {
      for (const name of await this.options.caches.keys()) {
        if (name === STATE_CACHE || name.startsWith(PLUGIN_CACHE_PREFIX)) await this.options.caches.delete(name);
      }
      this.openCaches.clear();
      this.current = EMPTY_STATE;
      this.loaded = Promise.resolve(EMPTY_STATE);
    });
  }

  /**
   * Drops retired generations once no live window occupies them, and plugin
   * caches no state references (an install interrupted by the worker stopping).
   */
  collectGarbage(): Promise<void> {
    return this.exclusive(() => this.collectGarbageLocked());
  }

  private async collectGarbageLocked(keepClients: readonly string[] = []): Promise<void> {
    let state = await this.state();
    const liveIds = await this.windowIds();
    let leases = state.clientLeases ?? {};
    let leasesChanged = false;
    if (liveIds !== undefined) {
      const liveSet = new Set(liveIds);
      const keepSet = new Set(keepClients);
      const nextLeases: Record<string, ClientLease> = {};
      for (const [id, lease] of Object.entries(leases)) {
        if (liveSet.has(id) || keepSet.has(id)) nextLeases[id] = lease;
        else leasesChanged = true;
      }
      if (leasesChanged) leases = nextLeases;
    }
    const plugins = { ...state.plugins };
    let pluginsChanged = false;
    const droppedCaches: string[] = [];
    const pagesOpen = liveIds === undefined ? ((await this.options.pagesOpen?.()) ?? false) : false;
    for (const plugin of Object.values(state.plugins)) {
      const retired = retiredOf(plugin);
      if (retired.length === 0) continue;
      const unknownLive = liveIds !== undefined && liveIds.some((id) => leases[id]?.plugins === undefined);
      const kept: Generation[] = [];
      for (const generation of retired) {
        let occupied = false;
        if (liveIds === undefined) {
          occupied = pagesOpen;
        } else if (unknownLive) {
          occupied = true;
        } else {
          for (const id of liveIds) {
            const mapped = leases[id]?.plugins[plugin.manifest.id];
            // A window whose lease predates this plugin may still have loaded it;
            // keep the old generation until that window refreshes or closes.
            if (mapped === undefined || mapped === generation.cache) {
              occupied = true;
              break;
            }
          }
        }
        if (occupied) kept.push(generation);
        else droppedCaches.push(generation.cache);
      }
      if (kept.length !== retired.length) {
        plugins[plugin.manifest.id] = withOldGenerations(plugin, kept);
        pluginsChanged = true;
      }
    }
    if (leasesChanged || pluginsChanged) {
      state = {
        ...state,
        ...(leasesChanged ? { clientLeases: leases } : {}),
        ...(pluginsChanged ? { plugins } : {}),
      };
      await this.commit(state);
      for (const name of droppedCaches) await this.dropCache(name);
    }
    const referenced = new Set<string>();
    for (const plugin of Object.values(state.plugins)) {
      referenced.add(plugin.cache);
      for (const generation of retiredOf(plugin)) referenced.add(generation.cache);
    }
    for (const name of await this.options.caches.keys()) {
      if (!name.startsWith(PLUGIN_CACHE_PREFIX) || referenced.has(name)) continue;
      const stamp = /:([0-9a-z]+)-[0-9a-z]*$/.exec(name)?.[1];
      const created = stamp === undefined ? 0 : parseInt(stamp, 36);
      if (this.now() - created > ORPHAN_GRACE_MS) await this.dropCache(name);
    }
  }

  private cache(name: string): Promise<Cache> {
    let cache = this.openCaches.get(name);
    if (cache === undefined) {
      cache = this.options.caches.open(name);
      this.openCaches.set(name, cache);
    }
    return cache;
  }

  private async dropCache(name: string): Promise<void> {
    this.openCaches.delete(name);
    await this.options.caches.delete(name);
  }

  private files(generation: Generation): ReadonlySet<string> {
    let set = this.fileSets.get(generation);
    if (set === undefined) {
      set = new Set(generation.files);
      this.fileSets.set(generation, set);
    }
    return set;
  }

  private lazyFiles(generation: Generation): ReadonlyMap<string, LazyFile> {
    let map = this.lazyMaps.get(generation);
    if (map === undefined) {
      map = new Map((generation.lazy ?? []).map((file) => [file.path, file] as const));
      this.lazyMaps.set(generation, map);
    }
    return map;
  }

  /**
   * Downloads a lazy file the first time it is requested, verifying it before it is
   * stored. Concurrent requests for the same file share one download. Does nothing for
   * a file that is not lazy; the caller then reports it as missing.
   */
  private fetchLazy(generation: Generation, cache: Cache, path: string): Promise<void> {
    const entry = this.lazyFiles(generation).get(path);
    if (entry === undefined || generation.base === undefined) return Promise.resolve();
    const key = `${generation.cache}\0${path}`;
    let pending = this.lazyInflight.get(key);
    if (pending === undefined) {
      pending = this.fetchInto(cache, generation.base, entry, null).finally(() => {
        this.lazyInflight.delete(key);
      });
      this.lazyInflight.set(key, pending);
    }
    return pending;
  }

  // ---------------------------------------------------------------- serving

  route(request: KernelRequest): Route | null {
    return routeRequest(new URL(request.url), request.method, this.origin);
  }

  /** `clientId` is the fetch event's; `navigationClientId` is the new page's client id on navigations. */
  async respond(request: KernelRequest, route: Route, clientId = '', navigationClientId = ''): Promise<Response> {
    try {
      switch (route.kind) {
        case 'api':
          return await this.api(request, route.name, clientId);
        case 'cloudflare':
          return await this.relayCloudflare(request, route.path, clientId);
        case 'kernel-page':
          if (request.mode === 'navigate') {
            await this.prepareNavigation(clientId, navigationClientId, false).catch((error: unknown) => this.options.log?.('could not prepare navigation', error));
          }
          return html(200, kernelPage(this.options.kernelVersion));
        case 'not-found':
          return text(404, 'Not found');
        case 'plugin':
          return await this.servePlugin(request, route.id, route.path);
        case 'manager':
          return await this.serveManager(request, clientId, navigationClientId);
      }
    } catch (error) {
      this.options.log?.(`kernel failed to answer ${request.url}`, error);
      if (request.mode === 'navigate') return html(503, recoveryPage(errorCode(error), errorMessage(error)));
      return text(503, `plugin system error: ${errorMessage(error)}`);
    }
  }

  /**
   * Runs before a page navigation: checks for official updates, records which
   * generation the new window is using, and drops generations no window needs.
   */
  private prepareNavigation(clientId: string, navigationClientId: string, ensure: boolean): Promise<void> {
    return this.exclusive(async () => {
      const targetId = navigationClientId === '' ? clientId : navigationClientId;
      const state = await this.state();
      const active = state.activeManager === null ? undefined : state.plugins[state.activeManager];
      let checkUpdates = active !== undefined;
      if (active === undefined && ensure) {
        const registryChecked = await this.ensureManagerLocked();
        checkUpdates = !registryChecked;
      }
      if (checkUpdates) {
        try {
          const registry = await this.registry();
          const report = await this.checkUpdatesLocked(registry);
          for (const failure of report.failed) this.options.log?.(`update of ${failure.id} failed: ${failure.message}`);
          await this.recordUpdateCheck();
        } catch (error) {
          this.options.log?.('update check failed', error);
        }
      }
      if (targetId !== '') await this.assignLeaseLocked(targetId);
      await this.collectGarbageLocked(targetId === '' ? [] : [targetId]);
    });
  }

  private async assignLeaseLocked(clientId: string): Promise<void> {
    const state = await this.state();
    const plugins: Record<string, string> = {};
    for (const plugin of Object.values(state.plugins)) plugins[plugin.manifest.id] = plugin.cache;
    const existing = state.clientLeases?.[clientId];
    if (existing !== undefined && samePluginMap(existing.plugins, plugins)) return;
    await this.commit({
      ...state,
      clientLeases: { ...(state.clientLeases ?? {}), [clientId]: { plugins } },
    });
  }

  private async windowIds(): Promise<readonly string[] | undefined> {
    const hook = this.options.windowClients;
    if (hook === undefined) return undefined;
    try {
      return await hook();
    } catch (error) {
      this.options.log?.('could not list open windows', error);
      return undefined;
    }
  }

  private async serveManager(request: KernelRequest, clientId: string, navigationClientId: string): Promise<Response> {
    const navigate = request.mode === 'navigate';
    if (navigate) await this.prepareNavigation(clientId, navigationClientId, true);
    let state = await this.state();
    if (state.activeManager === null || state.plugins[state.activeManager] === undefined) {
      if (!navigate) return text(503, 'no manager is installed');
      await this.ensureManager();
      state = await this.state();
    }
    const id = state.activeManager;
    const manager = id === null ? undefined : state.plugins[id];
    if (manager === undefined) return html(503, recoveryPage('not-installed', 'no manager is installed'));

    const url = new URL(request.url);
    try {
      return await this.serveFrom(request, manager, url.pathname.slice(1), '/', true);
    } catch (error) {
      if (!(error instanceof KernelError && error.code === 'storage-missing') || !navigate) throw error;
      // The browser evicted the files; fetch them again from where they came from.
      await this.repair(manager.manifest.id);
      const repaired = (await this.state()).plugins[manager.manifest.id];
      if (repaired === undefined) throw error;
      return this.serveFrom(request, repaired, url.pathname.slice(1), '/', true);
    }
  }

  private async servePlugin(request: KernelRequest, id: string, path: string): Promise<Response> {
    const state = await this.state();
    const plugin = state.plugins[id];
    if (plugin === undefined) return text(404, `plugin "${id}" is not installed`);
    const prefix = `/__plugins/${id}/`;
    if (new URL(request.url).pathname === `/__plugins/${id}`) {
      return this.redirect(request, prefix);
    }
    return this.serveFrom(request, plugin, path, prefix, false);
  }

  private async serveFrom(
    request: KernelRequest,
    plugin: InstalledPlugin,
    encodedPath: string,
    prefix: string,
    isManager: boolean,
  ): Promise<Response> {
    const resolved = resolvePath(this.files(plugin), encodedPath);
    if (resolved === 'bad-path') return text(400, 'Bad request path');
    if (resolved !== null && 'redirect' in resolved) {
      return this.redirect(request, `${prefix}${encodePath(resolved.redirect.slice(0, -1))}/`);
    }
    if (resolved !== null) {
      const lazy = this.lazyFiles(plugin).has(resolved.file);
      try {
        return await this.serveFile(request, plugin, resolved.file, 200);
      } catch (error) {
        // A lazy file of a version the server no longer hosts (the site was redeployed):
        // look for a newer official version now instead of waiting for the next scheduled check.
        if (!lazy || !(error instanceof KernelError) || error.code !== 'fetch-failed') throw error;
        const fresh = await this.refreshOfficial(plugin.manifest.id).catch(() => undefined);
        if (fresh === undefined || (fresh.digest === plugin.digest && fresh.base === plugin.base)) throw error;
        return this.serveFrom(request, fresh, encodedPath, prefix, isManager);
      }
    }

    // A page loaded before an update may still ask for files of the version it came from.
    for (const generation of retiredOf(plugin)) {
      const old = resolvePath(this.files(generation), encodedPath);
      if (old === 'bad-path') return text(400, 'Bad request path');
      if (old !== null && 'redirect' in old) {
        return this.redirect(request, `${prefix}${encodePath(old.redirect.slice(0, -1))}/`);
      }
      if (old !== null) return this.serveFile(request, generation, old.file, 200);
    }
    if (isManager && this.files(plugin).has('404.html')) {
      return this.serveFile(request, plugin, '404.html', 404);
    }
    return text(404, 'Not found');
  }

  /**
   * Installs a newer version of an official plugin right away, ignoring the update interval,
   * and returns the plugin as it is afterwards. Third-party plugins only change when asked.
   */
  private async refreshOfficial(id: string): Promise<InstalledPlugin | undefined> {
    await this.exclusive(async () => {
      const plugin = (await this.state()).plugins[id];
      if (plugin === undefined) return;
      const source = parseSource(plugin.source);
      if (source.kind !== 'official') return;
      const registry = await this.registry();
      const pinned = this.channelPinned(plugin);
      const currentChannel = plugin.channel ?? 'stable';
      const channel = this.automaticChannel(plugin, registry) ?? (pinned ? currentChannel : undefined);
      if (channel === undefined) return;
      const entry = registryEntry(registry, source.id, channel);
      if (entry === undefined || (channel === 'stable' && isPrerelease(entry.version)) ||
          (pinned && channel !== 'stable' && entry.digest !== plugin.digest) || this.isCurrent(plugin, registry, channel)) return;
      await this.installLocked(source, false, registry, channel, pinned);
    });
    return (await this.state()).plugins[id];
  }

  private redirect(request: KernelRequest, path: string): Response {
    const url = new URL(request.url);
    const headers = new Headers({ location: `${path}${url.search}` });
    for (const [name, value] of ISOLATION_HEADERS) headers.set(name, value);
    return new Response(null, { status: 308, headers });
  }

  private async serveFile(request: KernelRequest, generation: Generation, path: string, status: number): Promise<Response> {
    const cache = await this.cache(generation.cache);
    const key = fileKey(this.origin, path);
    let stored = await cache.match(key);
    if (stored === undefined) {
      // A lazy file is fetched on first use; anything else that is gone was evicted.
      await this.fetchLazy(generation, cache, path);
      stored = await cache.match(key);
    }
    if (stored === undefined) {
      throw new KernelError('storage-missing', `the stored copy of "${path}" is gone`);
    }
    const headers = new Headers();
    headers.set('content-type', stored.headers.get('content-type') ?? contentTypeOf(path));
    for (const [name, value] of ISOLATION_HEADERS) headers.set(name, value);
    headers.set('accept-ranges', 'bytes');
    if (new URL(request.url).pathname === '/__plugins/online-gal.diagnostics/diagnostics-worker.js') {
      headers.set('content-security-policy', "default-src 'none'");
    }

    const head = request.method === 'HEAD';
    const range = status === 200 ? request.headers.get('range') : null;
    if (range === null) {
      const length = stored.headers.get('content-length');
      if (length !== null) headers.set('content-length', length);
      return new Response(head ? null : stored.body, { status, headers });
    }

    const blob = await stored.blob();
    const wanted = parseRange(range, blob.size);
    if (wanted === 'unsatisfiable') {
      headers.set('content-range', `bytes */${blob.size}`);
      return new Response(null, { status: 416, headers });
    }
    if (wanted === null) {
      headers.set('content-length', String(blob.size));
      return new Response(head ? null : blob, { status, headers });
    }
    headers.set('content-range', `bytes ${wanted.start}-${wanted.end}/${blob.size}`);
    headers.set('content-length', String(wanted.end - wanted.start + 1));
    return new Response(head ? null : blob.slice(wanted.start, wanted.end + 1), { status: 206, headers });
  }

  // ---------------------------------------------------------------- API

  private async api(request: KernelRequest, name: string, clientId: string): Promise<Response> {
    try {
      // A cross-site form can POST here as a top-level navigation; same-origin
      // `fetch` from a plugin page never has this mode.
      if (request.mode === 'navigate') {
        throw new KernelError('request-invalid', 'the kernel API is not reachable by navigation');
      }
      if (name.startsWith('account/')) return await this.accountApi(request, name.slice('account/'.length), clientId);
      if (request.method === 'GET') {
        if (name === 'state') return json(200, { ok: true, ...(await this.status()) });
        if (name === 'registry') {
          const registry = await this.registry();
          return json(200, { ok: true, registry, defaultChannel: defaultManagerChannel(registry, this.options.defaultManager) ?? null });
        }
        throw new KernelError('request-invalid', `unknown kernel API "${name}"`);
      }
      if (request.method !== 'POST') {
        throw new KernelError('request-invalid', `the kernel API does not accept ${request.method}`);
      }
      const contentType = request.headers.get('content-type') ?? '';
      if (!contentType.startsWith('application/json')) {
        throw new KernelError('request-invalid', 'kernel API requests must be application/json');
      }
      let body: unknown;
      try {
        body = await request.json();
      } catch {
        throw new KernelError('request-invalid', 'the request body is not valid JSON');
      }
      if (!isRecord(body)) throw new KernelError('request-invalid', 'the request body must be an object');
      const field = (key: string): string => {
        const value = body[key];
        if (typeof value !== 'string' || value === '') {
          throw new KernelError('request-invalid', `"${key}" must be a non-empty string`);
        }
        return value;
      };

      switch (name) {
        case 'install': {
          const channel = body.channel;
          if (channel !== undefined && !isReleaseChannel(channel)) {
            throw new KernelError('request-invalid', 'invalid release channel');
          }
          const plugin = await this.install(field('source'), { activate: body.activate === true, channel });
          return json(200, { ok: true, plugin });
        }
        case 'uninstall':
          await this.uninstall(field('id'));
          return json(200, { ok: true });
        case 'activate':
          await this.activate(field('id'));
          return json(200, { ok: true });
        case 'update':
          return json(200, { ok: true, ...(await this.checkUpdates()) });
        case 'reset':
          await this.reset();
          return json(200, { ok: true });
        default:
          throw new KernelError('request-invalid', `unknown kernel API "${name}"`);
      }
    } catch (error) {
      return errorResponse(error);
    }
  }

  // ---------------------------------------------------------------- account (openspec cf-account-admin)

  private account(): CloudflareAccount {
    if (this.options.vault === undefined) {
      throw new KernelError('account-unavailable', 'this kernel has no credential vault');
    }
    this.cloudflareAccount ??= new CloudflareAccount({
      origin: this.origin,
      siteHost: this.options.siteHost ?? new URL(this.origin).hostname,
      fetch: this.options.fetch,
      vault: new Vault(this.options.vault),
      now: this.now,
      privateRelay: true,
    });
    return this.cloudflareAccount;
  }

  /**
   * Only the official manager's own pages and workers may use the account (design.md A3): the
   * active manager must come from `official:`, and the asking client must be one of its pages,
   * not a plugin page or the kernel page. A request whose client is unknown is refused.
   */
  private async assertAccountCaller(clientId: string): Promise<void> {
    const state = await this.state();
    const manager = state.activeManager === null ? undefined : state.plugins[state.activeManager];
    if (manager === undefined || parseSource(manager.source).kind !== 'official') {
      throw new KernelError('account-forbidden', 'the account is only available to the official manager');
    }
    const url = clientId === '' || this.options.clientUrl === undefined ? undefined : await this.options.clientUrl(clientId);
    if (url === undefined) throw new KernelError('account-forbidden', 'the page asking for the account cannot be identified');
    const caller = new URL(url);
    const path = caller.pathname;
    const inside = (prefix: string): boolean => path === prefix || path.startsWith(`${prefix}/`);
    if (caller.origin !== this.origin || inside('/__plugins') || inside('/__kernel')) {
      throw new KernelError('account-forbidden', 'the account is only available to the official manager');
    }
  }

  private async accountApi(request: KernelRequest, rest: string, clientId: string): Promise<Response> {
    const slash = rest.indexOf('/');
    const provider = slash < 0 ? rest : rest.slice(0, slash);
    const action = slash < 0 ? '' : rest.slice(slash + 1);
    if (provider !== CLOUDFLARE) throw new KernelError('request-invalid', `unknown account provider "${provider}"`);
    await this.assertAccountCaller(clientId);
    const account = this.account();
    if (request.method === 'GET' && action === 'status') {
      return json(200, { ok: true, status: await account.status() });
    }
    if (request.method !== 'POST') {
      throw new KernelError('request-invalid', `the account API does not accept ${request.method} ${action}`);
    }
    switch (action) {
      case 'import-entry': {
        const type = request.headers.get('content-type')?.split(';', 1)[0]?.trim().toLowerCase();
        if (type !== 'application/json') {
          throw new KernelError('request-invalid', 'entry import requires application/json');
        }
        let body: unknown;
        try {
          body = await request.json();
        } catch {
          throw new KernelError('request-invalid', 'entry import requires a JSON object');
        }
        if (!isRecord(body) || !validCfEntry(body.segment)) {
          throw new KernelError('request-invalid', 'entry import requires a valid route segment');
        }
        await account.setEntry(body.segment);
        return json(200, { ok: true });
      }
      case 'login':
        return json(200, { ok: true, login: await account.login() });
      case 'poll':
        return json(200, { ok: true, poll: await account.poll() });
      case 'logout':
        await account.logout();
        return json(200, { ok: true, status: await account.status() });
      default:
        throw new KernelError('request-invalid', `unknown account API "${action}"`);
    }
  }

  /**
   * A page's `/__cf/**` request. Only `/__cf/api/**` is relayed, with the token added; the
   * OAuth endpoints are the kernel's own business. Failures use Cloudflare's error envelope so
   * the browser cf reports them like any API error.
   */
  private async relayCloudflare(request: KernelRequest, pathAndQuery: string, clientId: string): Promise<Response> {
    try {
      if (request.mode === 'navigate' || !pathAndQuery.startsWith('/__cf/api/')) {
        throw new KernelError('account-forbidden', 'only manager requests to /__cf/api/** are relayed');
      }
      await this.assertAccountCaller(clientId);
      return await this.account().forward(request as Request, pathAndQuery);
    } catch (error) {
      const code = errorCode(error);
      const message = errorMessage(error);
      return json(STATUS_BY_CODE[code] ?? 500, {
        success: false,
        errors: [{ code, message }],
        messages: [],
        result: null,
        ok: false,
        error: { code, message },
      });
    }
  }
}

/** The lazy entries of a package, or `null` when every file is downloaded at install. */
function lazyOf(pkg: PluginPackage): LazyFile[] | null {
  const lazy = pkg.files
    .filter((file) => file.lazy === true)
    .map(({ path, size, sha256 }) => ({ path, size, sha256 }));
  return lazy.length === 0 ? null : lazy;
}

/** What a replaced version keeps while pages that loaded from it may still ask for its files. */
function generationOf(plugin: Generation): Generation {
  return {
    cache: plugin.cache,
    files: plugin.files,
    ...(plugin.lazy === undefined ? {} : { lazy: plugin.lazy }),
    ...(plugin.base === undefined ? {} : { base: plugin.base }),
  };
}

/** Every retired generation of a plugin, newest first. */
function retiredOf(plugin: InstalledPlugin): readonly Generation[] {
  return plugin.previous === undefined ? [...(plugin.retired ?? [])] : [plugin.previous, ...(plugin.retired ?? [])];
}

/** Rebuilds a plugin record with only the retired generations that are still needed. */
function withOldGenerations(plugin: InstalledPlugin, generations: readonly Generation[]): InstalledPlugin {
  const { previous: _previous, retired: _retired, ...rest } = plugin;
  if (generations.length === 0) return rest;
  const [previous, ...retired] = generations;
  return { ...rest, previous, ...(retired.length === 0 ? {} : { retired }) };
}

function samePluginMap(a: Readonly<Record<string, string>>, b: Readonly<Record<string, string>>): boolean {
  const aKeys = Object.keys(a);
  return aKeys.length === Object.keys(b).length && aKeys.every((key) => a[key] === b[key]);
}

function withoutPluginInLeases(leases: Readonly<Record<string, ClientLease>>, pluginId: string): Readonly<Record<string, ClientLease>> {
  let changed = false;
  const next: Record<string, ClientLease> = {};
  for (const [clientId, lease] of Object.entries(leases)) {
    if (lease.plugins[pluginId] === undefined) {
      next[clientId] = lease;
      continue;
    }
    changed = true;
    const plugins = { ...lease.plugins };
    delete plugins[pluginId];
    next[clientId] = { plugins };
  }
  return changed ? next : leases;
}

function sameOrigin(a: PluginSource, b: PluginSource): boolean {
  if (a.kind === 'official' && b.kind === 'official') return a.id === b.id;
  if (a.kind === 'github' && b.kind === 'github') {
    return a.owner.toLowerCase() === b.owner.toLowerCase() && a.repo.toLowerCase() === b.repo.toLowerCase();
  }
  return false;
}

// ---------------------------------------------------------------- built-in pages

function escapeHtml(value: string): string {
  return value.replace(/[&<>"']/g, (char) => `&#${char.charCodeAt(0)};`);
}

const PAGE_STYLE = `body{font:15px/1.6 system-ui,sans-serif;margin:0;background:#111;color:#ddd}
main{max-width:720px;margin:0 auto;padding:32px 20px}h1{font-size:20px;margin:0 0 4px}
small,.muted{color:#888}button{font:inherit;padding:6px 12px;margin:4px 6px 4px 0;border:1px solid #555;background:#222;color:#eee;border-radius:6px;cursor:pointer}
button:disabled{opacity:.5;cursor:default}input{font:inherit;padding:6px 8px;width:60%;background:#000;color:#eee;border:1px solid #555;border-radius:6px}
li{margin:6px 0}code{color:#9cf}.err{color:#f88;white-space:pre-wrap}`;

/** The kernel's own page at `/__kernel/`. It works with no manager at all. */
export function kernelPage(version: string): string {
  return `<!doctype html><html lang="zh-CN"><head><meta charset="utf-8"><meta name="viewport" content="width=device-width,initial-scale=1">
<title>插件系统</title><style>${PAGE_STYLE}</style></head><body><main>
<h1>插件系统</h1><small>内核 ${escapeHtml(version)}</small>
<p id="out" class="muted">读取中…</p><ul id="list"></ul>
<section aria-labelledby="channels-heading"><h2 id="channels-heading">官方版本</h2>
<p>自动频道优先使用正式版；正式版发布前，有 Beta 用 Beta，否则用 Alpha。手动选定的 Alpha / Beta 不会自动更新。切换前请先保存并退出正在运行的游戏。</p>
<p id="channels-status" role="status" class="muted"></p>
<div id="channels"></div></section>
<p><button data-act="update">检查更新</button><a href="/" target="_blank" rel="noopener">在新标签页打开管理器</a></p>
<p><input id="src" placeholder="github:owner/repo@tag"><button data-act="install">安装</button></p>
<p><button data-act="reset">清除全部插件并重置</button></p>
<p id="err" class="err"></p></main>
<script>
const $=(id)=>document.getElementById(id);
async function call(name,body){const r=await fetch('/__kernel/api/'+name,body===undefined?{}:{method:'POST',headers:{'content-type':'application/json'},body:JSON.stringify(body)});const j=await r.json();if(!j.ok)throw new Error(j.error.code+': '+j.error.message);return j;}
const labels={alpha:'Alpha',beta:'Beta',stable:'正式'};
async function refresh(){const s=await call('state');$('out').textContent='当前管理器：'+(s.activeManager??'无');const list=$('list');list.textContent='';
for(const p of s.plugins){const li=document.createElement('li');li.innerHTML='<b></b> <span class="muted"></span> ';li.querySelector('b').textContent=p.name+' '+p.version;li.querySelector('span').textContent=p.id+' · '+p.source+(p.channel?' · '+labels[p.channel]+(p.channelPinned?'（手动）':''):'')+(p.active?' · 当前管理器':'');
if(p.role==='manager'&&!p.active){const b=document.createElement('button');b.textContent='设为管理器';b.onclick=()=>run(()=>call('activate',{id:p.id}));li.append(b);}
if(!p.active){const b=document.createElement('button');b.textContent='卸载';b.onclick=()=>run(()=>call('uninstall',{id:p.id}));li.append(b);}list.append(li);}}
async function run(task){$('err').textContent='';for(const b of document.querySelectorAll('button'))b.disabled=true;try{await task();await refresh();}catch(e){$('err').textContent=String(e.message??e);}finally{for(const b of document.querySelectorAll('button'))b.disabled=false;}}
document.addEventListener('click',(e)=>{const act=e.target.dataset?.act;if(!act)return;
if(act==='manager')run(async()=>{const s=await call('state');await call('install',{source:'official:'+s.defaultManager,channel:e.target.dataset.channel,activate:true});$('channels-status').textContent='已切换。请在新标签页打开管理器以使用所选版本。';});
if(act==='update')run(async()=>{const r=await call('update',{});$('channels-status').textContent='已更新：'+(r.updated.join(', ')||'无')+(r.failed.length?'；更新失败：'+r.failed.map(x=>x.id).join(', '):'');});
if(act==='install')run(()=>call('install',{source:$('src').value.trim()}));
if(act==='reset'&&confirm('删除所有已安装的插件并注销插件系统？'))run(async()=>{await call('reset',{});const reg=await navigator.serviceWorker.getRegistration();await reg?.unregister();location.href='/';});});
run(async()=>{
try{
const s=await call('state');const {registry,defaultChannel}=await call('registry');
function button(text,channel){const b=document.createElement('button');b.type='button';b.dataset.act='manager';if(channel)b.dataset.channel=channel;b.textContent=text;$('channels').append(' ',b);}
if(defaultChannel)button('跟随默认 · '+labels[defaultChannel]);
const stable=registry.plugins[s.defaultManager];if(stable&&!stable.version.split('+',1)[0].includes('-'))button('选择 正式','stable');
for(const channel of ${JSON.stringify(PREVIEW_CHANNELS)}){
const preview=registry.channels?.[channel];if(!Object.hasOwn(preview?.plugins??{},s.defaultManager))continue;
button('选择 '+labels[channel]+' · '+preview.label,channel);}
}catch{$('channels-status').textContent='暂时无法读取可选版本。';}
});
</script></body></html>`;
}

/** Shown instead of the manager when the kernel cannot serve it. */
export function recoveryPage(code: string, message: string): string {
  return `<!doctype html><html lang="zh-CN"><head><meta charset="utf-8"><meta name="viewport" content="width=device-width,initial-scale=1">
<title>插件系统</title><style>${PAGE_STYLE}</style></head><body><main>
<h1>管理器暂时无法打开</h1><p class="err">${escapeHtml(code)}: ${escapeHtml(message)}</p>
<p><button onclick="location.reload()">重试</button><a href="/__kernel/"><button>打开插件系统</button></a></p>
</main></body></html>`;
}
