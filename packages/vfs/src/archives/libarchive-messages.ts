export type LibarchiveFormat = 'rar4' | 'rar5' | '7z';

export interface Lzma2Folder {
  readonly offset: number;
  readonly packed: number;
  readonly unpacked: number;
  readonly property: number;
}

export interface Lzma2Packet {
  readonly length: number;
  readonly expected: number;
  readonly emit: boolean;
}

export interface LibarchiveHeader {
  readonly ordinal: number;
  readonly path: string;
  readonly size: number;
  readonly isDirectory: boolean;
  readonly workBefore?: number;
  readonly lzma2?: Lzma2Folder;
}

export type LibarchiveCommand =
  | { readonly op: 'open'; readonly format: LibarchiveFormat; readonly size: number }
  | { readonly op: 'index' }
  | { readonly op: 'select'; readonly ordinal: number }
  | { readonly op: 'seek'; readonly offset: number }
  | { readonly op: 'packets'; readonly property?: number; readonly input: Uint8Array; readonly packets: Lzma2Packet[] }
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
