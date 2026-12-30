export type Range = readonly [startMs: number, endMs: number];
export type Edit = { engine: "copy" }
  | { engine: "smart"; copied: number; encoded: number; surfaces: number }
  | { engine: "ffmpeg"; encoded: number };
export declare function bloodflow(binary?: string): {
  trim(input: string, output: string, ranges: readonly Range[]): Promise<Edit>;
  split(input: string, directory: string, ranges: readonly Range[]): Promise<void>;
  speechRanges(input: string): Promise<Range[]>;
  removeSilence(input: string, output: string): Promise<Edit & {keep_ms: Range[]}>;
};
