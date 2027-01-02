/** Public views from /__kernel/api. The manager never imports or opens the worker's caches. */
export type Channel = 'stable' | 'alpha' | 'beta';
export const channelLabels = { stable: '正式', alpha: 'Alpha', beta: 'Beta' };

interface RegistryResponse {
  defaultChannel: Channel | null;
  registry: {
    plugins: Record<string, { version: string }>;
    channels?: Partial<Record<'alpha' | 'beta', { label: string; plugins: Record<string, unknown> }>>;
  };
}

export interface InstalledPlugin {
  id: string;
  name: string;
  version: string;
  source: string;
  role?: string;
  active: boolean;
  channel?: Channel;
  channelPinned?: boolean;
  attestation?: 'verified' | 'unverified' | 'revoked';
}

export interface KernelStatus {
  kernelVersion: string;
  defaultManager: string;
  activeManager: string | null;
  lastUpdateCheck: number;
  plugins: InstalledPlugin[];
}

interface UpdateReport {
  updated: string[];
  failed: { id: string; code: string; message: string }[];
}

async function call<T>(action: string, body?: object): Promise<T> {
  if (!navigator.serviceWorker?.controller) {
    throw new Error('插件系统未接管此页面。请使用包含插件系统的站点构建，并允许浏览器运行 Service Worker。');
  }
  const response = await fetch(`/__kernel/api/${action}`, {
    cache: 'no-store',
    ...(body && { method: 'POST', headers: { 'Content-Type': 'application/json' }, body: JSON.stringify(body) }),
  });
  if (!response.headers.get('content-type')?.includes('application/json')) {
    throw new Error('插件系统未就绪，请刷新页面后重试。');
  }
  const result = await response.json();
  if (!response.ok || result.ok !== true) {
    throw new Error(result.error ? `${result.error.code}：${result.error.message}` : `插件请求失败（HTTP ${response.status}）`);
  }
  return result;
}

export const plugins = {
  state: () => call<KernelStatus>('state'),
  async managerChoices(id: string) {
    const { registry, defaultChannel } = await call<RegistryResponse>('registry');
    const choices: { label: string; channel?: Channel }[] = [];
    if (defaultChannel) choices.push({ label: '跟随默认 · ' + channelLabels[defaultChannel] });
    const stable = registry.plugins[id];
    if (stable && !/^[^+]*-/.test(stable.version)) choices.push({ label: '选择 正式', channel: 'stable' });
    for (const channel of ['alpha', 'beta'] as const) {
      const preview = registry.channels?.[channel];
      if (preview?.plugins[id]) choices.push({ label: '选择 ' + channelLabels[channel] + ' · ' + preview.label, channel });
    }
    return choices;
  },
  install: (source: string, activate = false, channel?: Channel) =>
    call<{ plugin: InstalledPlugin }>('install', { source, activate, channel }),
  activate: (id: string) => call<void>('activate', { id }),
  uninstall: (id: string) => call<void>('uninstall', { id }),
  update: () => call<UpdateReport>('update', {}),
  async reset() {
    await call('reset', {});
    const registration = await navigator.serviceWorker.getRegistration();
    await registration?.unregister();
    location.assign('/');
  },
};
