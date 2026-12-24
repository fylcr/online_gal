// Surface used by the dedicated worker, including Emscripten's internal stream hooks.
interface WorkerFS {
  stream_ops: {
    read(stream: unknown, heap: Int8Array, start: number, length: number, position: number): number;
  };
}

interface SevenZip {
  WORKERFS: WorkerFS;
  FS: {
    mkdir(path: string): void;
    mount(fs: WorkerFS, options: { blobs: { name: string; data: { size: number } }[] }, path: string): void;
    write(stream: { fd: number }, heap: Int8Array, start: number, length: number): number;
  };
  callMain(args: string[]): number;
}

export default function createSevenZip(options: {
  locateFile(name: string): string;
  stdin(): number | null;
  print(line: string): void;
  printErr(line: string): void;
}): Promise<SevenZip>;
