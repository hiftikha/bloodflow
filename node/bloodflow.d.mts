export type Range = readonly [startMs: number, endMs: number];
export type VideoStats = {
  decoded: number;
  encoded: number;
  hardware_frames: number;
  width: number;
  height: number;
  audio_tracks: number;
  subtitle_tracks: number;
  output: "libx264" | "libx265" | "h264_videotoolbox" | "hevc_videotoolbox" | "check" | "y4m" | "yuv420p";
};
export type EncodeOptions = {
  codec?: "h264" | "hevc";
  videoOnly?: boolean;
} & (
  | { hardware: true; bitrate?: number | string; crf?: never; preset?: never }
  | ({ hardware?: false; preset?: "veryfast" | "ultrafast" | "fast" | "medium" | "slow" } &
    ({ crf?: number; bitrate?: never } | { bitrate: number | string; crf?: never }))
);
export type Edit = { engine: "copy" }
  | { engine: "smart"; copied: number; encoded: number; surfaces: number }
  | { engine: "ffmpeg"; encoded: number };
export declare function bloodflow(binary?: string): {
  encode(input: string, output: string, options?: EncodeOptions): Promise<VideoStats>;
  decode(input: string, output?: string, options?: { hardware?: boolean }): Promise<VideoStats>;
  trim(input: string, output: string, ranges: readonly Range[]): Promise<Edit>;
  split(input: string, directory: string, ranges: readonly Range[]): Promise<void>;
  speechRanges(input: string): Promise<Range[]>;
  removeSilence(input: string, output: string): Promise<Edit & {keep_ms: Range[]}>;
};
