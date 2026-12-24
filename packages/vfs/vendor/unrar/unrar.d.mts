interface Unrar {
  verified?: boolean;
  ccall(name: 'start', result: 'number', types: ['string', 'number'], args: [string, number]): number;
  _unpack(part: number, offset: number): number;
}

export default function createUnrar(options: {
  locateFile(path: string): string;
  sizes: number[];
  readBytes(part: number, offset: number, heap: Uint8Array, dest: number, length: number): void;
  member(path: string, size: number, packed: number, flags: number, part: number, offset: number): void;
  outputBytes(heap: Uint8Array, ptr: number, length: number): void;
}): Promise<Unrar>;
