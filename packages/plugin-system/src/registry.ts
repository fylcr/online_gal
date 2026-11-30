import { KernelError } from './errors.js';
import { safeRelativePath } from './format.js';

export type ReleaseChannel = 'stable' | 'alpha' | 'beta';
export type PreviewChannel = Exclude<ReleaseChannel, 'stable'>;
export const PREVIEW_CHANNELS = ['alpha', 'beta'] as const;

export interface RegistryEntry {
  readonly version: string;
  readonly digest: string;
  readonly path: string;
  readonly name?: string;
  readonly description?: string;
  readonly role?: string;
}

export interface RegistryChannel {
  readonly label: string;
  readonly plugins: Readonly<Record<string, RegistryEntry>>;
}

export interface Registry {
  readonly format: 1;
  readonly plugins: Readonly<Record<string, RegistryEntry>>;
  readonly channels?: Readonly<Partial<Record<PreviewChannel, RegistryChannel>>>;
}

export function isReleaseChannel(value: unknown): value is ReleaseChannel {
  return value === 'stable' || value === 'alpha' || value === 'beta';
}

/** SemVer prerelease identifiers precede +build metadata (which may itself contain dashes). */
export function isPrerelease(version: string): boolean {
  return version.split('+', 1)[0]!.includes('-');
}

export function registryEntry(registry: Registry, id: string, channel: ReleaseChannel): RegistryEntry | undefined {
  const entries = channel === 'stable' ? registry.plugins : registry.channels?.[channel]?.plugins;
  return entries && Object.hasOwn(entries, id) ? entries[id] : undefined;
}

export function defaultManagerChannel(registry: Registry, id: string): ReleaseChannel | undefined {
  const stable = registryEntry(registry, id, 'stable');
  if (stable !== undefined && !isPrerelease(stable.version)) return 'stable';
  if (registryEntry(registry, id, 'beta') !== undefined) return 'beta';
  if (registryEntry(registry, id, 'alpha') !== undefined) return 'alpha';
  return undefined;
}

const record = (value: unknown): value is Record<string, unknown> =>
  typeof value === 'object' && value !== null && !Array.isArray(value);

export function parseRegistry(value: unknown): Registry {
  const invalid = (message: string): never => { throw new KernelError('registry-invalid', message); };
  if (!record(value) || value.format !== 1 || !record(value.plugins)) {
    return invalid('the official registry is not format 1');
  }
  const validate = (plugins: Record<string, unknown>, strict: boolean) => {
    for (const [id, entry] of Object.entries(plugins)) {
      if (!/^[a-z0-9]+(?:[.-][a-z0-9]+)*$/.test(id) || !record(entry) ||
          typeof entry.version !== 'string' || typeof entry.digest !== 'string' || !/^[0-9a-f]{64}$/.test(entry.digest) ||
          typeof entry.path !== 'string' || !entry.path.endsWith('/') || safeRelativePath(entry.path.slice(0, -1)) === null ||
          (strict && (entry.path.split('/').length !== 4 || !entry.path.startsWith('p/' + id + '/') ||
            !/^[0-9a-f]{16}\/$/.test(entry.path.slice(id.length + 3))))) {
        invalid('the official registry entry for "' + id + '" is malformed');
      }
    }
  };
  validate(value.plugins, false);
  if (value.channels !== undefined) {
    if (!record(value.channels)) return invalid('invalid release channels');
    for (const [name, channel] of Object.entries(value.channels)) {
      if ((name !== 'alpha' && name !== 'beta') || !record(channel) || !record(channel.plugins) ||
          typeof channel.label !== 'string' || channel.label.length === 0 || channel.label.length > 80) {
        return invalid('invalid release channel ' + name);
      }
      validate(channel.plugins, true);
    }
  }
  return value as unknown as Registry;
}
