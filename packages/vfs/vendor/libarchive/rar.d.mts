interface Module {
  readonly HEAPU8: Uint8Array;
  UTF8ToString(pointer: number): string;
  ccall(name: 'rar_open' | 'rar_next' | 'rar_block' | 'rar_seek', type: 'number', args: 'number'[], values: number[], options: { async: true }): Promise<number>;
  _rar_new(size: number): number;
  _rar_path(reader: number): number;
  _rar_size(reader: number): number;
  _rar_type(reader: number): number;
  _rar_link(reader: number): number;
  _rar_encrypted(reader: number): number;
  _rar_error(reader: number): number;
  _rar_block_pointer(reader: number): number;
  _rar_block_size(reader: number): number;
  _rar_block_offset(reader: number): number;
}

export default function createModule(options: {
  locateFile: (name: string) => string;
  readRange: (offset: number, length: number, destination: number) => Promise<number>;
}): Promise<Module>;
