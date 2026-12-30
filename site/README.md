# Bloodflow documentation

The static site lives at [notfortext.com/bloodflow](https://notfortext.com/bloodflow). Build with Node 22 or later and Python 3. The guide and workflow pages are generated from the project's Markdown. The measurements come from the checked-in benchmark reports.

```sh
npm ci --prefix site
npm run build --prefix site
npm test --prefix site
```

The build writes the publishable directory under `.local/bloodflow-docs/bloodflow/`. Serve that directory at `/bloodflow/`, and map both `/bloodflow` and `/bloodflow/` to its index. Upload assets before HTML. The site has no runtime dependencies on a server, CDN or third-party API.

After benchmarking, run `make charts` and `npm run art --prefix site` to update the README graphs, pre-rendered vials and 1200 × 630 social card. The renderer and browser tests use a local Chrome installation. Set `CHROME_PATH` to use another Chromium executable. They intercept the documentation origin locally and never contact production.

## Credits

The [WebGL glass vials](https://github.com/anomalyco/spaceman/blob/9598a58c16a5d328a3fe8b48214537d9db229e15/website/public/blood/vials.js) are adapted from Kit Langton's [Spaceman for Blood](https://anoma.ly/spaceman/blood/) under the [MIT license](assets/Spaceman-MIT.txt). The renderer accepts Bloodflow's benchmark ratios, supports switching comparisons and renders a static fallback for each pair.

The layout and social preview take inspiration from [Blood](https://blood-lang.org/). [OpenMono](assets/fonts/OpenMono-OFL.txt) and [Anton](assets/fonts/anton-OFL.txt) are distributed under the SIL Open Font License. Font files come from [Blood's landing page assets](https://github.com/anomalyco/blood/tree/d2dadbdd3ae3366183bf00401e00e6e21c953bc1/site/vendor/landing-base/public/fonts). Bloodflow is an independent project.
