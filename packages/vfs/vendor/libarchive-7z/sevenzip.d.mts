interface Module {
  readonly HEAPU8: Uint8Array;
  UTF8ToString(pointer: number): string;
  ccall(name: 'sevenzip_open' | 'sevenzip_next' | 'sevenzip_block', type: 'number', args: 'number'[], values: number[], options: { async: true }): Promise<number>;
  _sevenzip_new(size: number): number;
  _sevenzip_path(reader: number): number;
  _sevenzip_size(reader: number): number;
  _sevenzip_work_before(reader: number): number;
  _sevenzip_lzma2(reader: number): number;
  _sevenzip_begin(property: number): number;
  _sevenzip_packet(length: number, expected: number): number;
  _sevenzip_type(reader: number): number;
  _sevenzip_link(reader: number): number;
  _sevenzip_encrypted(reader: number): number;
  _sevenzip_error(reader: number): number;
  _sevenzip_block_pointer(reader: number): number;
  _sevenzip_block_size(reader: number): number;
  _sevenzip_block_offset(reader: number): number;
  _sevenzip_free(reader: number): void;
}

export default function createModule(options: {
  locateFile: (name: string) => string;
  readRange: (offset: number, length: number, destination: number) => Promise<number>;
}): Promise<Module>;
