// No shell or native Node addon. Pass a built CLI path or use PATH.
import { execFile } from "node:child_process";
import { promisify } from "node:util";

const run = promisify(execFile);

function bounds(ranges, adjacent = false) {
  if (!Array.isArray(ranges) || !ranges.length) throw new RangeError("Empty edit");
  let last = -1;
  const args = [];
  for (const pair of ranges) {
    if (!Array.isArray(pair) || pair.length !== 2) throw new RangeError("Expected pairs");
    for (const [i, ms] of pair.entries()) {
      if (!Number.isSafeInteger(ms) || ms < 0 || ms > 2147483647 ||
          ms < last || (ms === last && (!adjacent || i !== 0)))
        throw new RangeError("Expected increasing millisecond bounds");
      args.push(String(ms));
      last = ms;
    }
  }
  return args;
}

export function bloodflow(binary = "bloodflow") {
  async function json(...args) {
    const { stdout } = await run(binary, args);
    return JSON.parse(stdout);
  }
  return {
    trim: (input, output, ranges) => json("trim", input, output, ...bounds(ranges)),
    async split(input, directory, ranges) {
      await run(binary, ["split", input, directory, ...bounds(ranges, true)]);
    },
    async speechRanges(input) {
      const { keep_ms } = await json("silence", input, "-", "--preview");
      return keep_ms;
    },
    removeSilence: (input, output) => json("silence", input, output),
  };
}
