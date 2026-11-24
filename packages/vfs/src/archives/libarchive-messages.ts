export type LibarchiveFormat = 'rar4' | 'rar5' | '7z';

export interface LibarchiveHeader {
  readonly ordinal: number;
  readonly path: string;
  readonly size: number;
  readonly isDirectory: boolean;
  readonly workBefore?: number;
}

export type LibarchiveCommand =
  | { readonly op: 'open'; readonly format: LibarchiveFormat; readonly size: number }
  | { readonly op: 'index' }
  | { readonly op: 'select'; readonly ordinal: number }
  | { readonly op: 'seek'; readonly offset: number }
  | { readonly op: 'block' };

export type LibarchiveResponse =
  | { readonly type: 'range'; readonly offset: number; readonly length: number }
  | { readonly type: 'error'; readonly message: string }
  | { readonly type: 'result'; readonly value: undefined | boolean | LibarchiveHeader | LibarchiveHeader[] | LibarchiveBlock | null };

export interface LibarchiveBlock {
  readonly offset: number;
  readonly bytes: Uint8Array;
}

export type LibarchiveRequest = LibarchiveCommand | { readonly op: 'range'; readonly bytes: Uint8Array };

export const ARCHIVE_INPUT_CHUNK = 64 * 1024;
export const ARCHIVE_OUTPUT_CHUNK = 1024 * 1024;
export const ARCHIVE_DECODE_BYTES = 512 * 1024 * 1024;
export const ARCHIVE_INDEX_BYTES = 8 * 1024 * 1024;
export const ARCHIVE_ENTRIES = 32_768;
