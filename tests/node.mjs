import { bloodflow } from "../node/bloodflow.mjs";
import { strict as assert } from "node:assert";
import { mkdtemp, rm, stat } from "node:fs/promises";
import { join } from "node:path";
import { tmpdir } from "node:os";

const tool = bloodflow("build/bloodflow");
const src = ".work/cut.mp4";
const dir = await mkdtemp(join(tmpdir(), "bloodflow-"));
try {
  const path = join(dir, "an edit $ (1).mp4");
  assert.deepEqual(await tool.trim(src, path, [[3200,6400]]), { engine: "copy" });
  await assert.rejects(tool.trim(src, path, [[3200,6400]]));
  await assert.rejects(tool.split(src, dir, [[0,100],[50,200]]), RangeError);
  await tool.split(src, dir, [[0,1600],[3200,4800]]);
  assert.ok((await stat(join(dir,"clip-1.mp4"))).size > 0);
  assert.deepEqual(await tool.speechRanges(src), [[0,32000]]);
  console.log("Node trim, split, silence preview and path checks passed");
} finally {
  await rm(dir, { recursive: true, force: true });
}
