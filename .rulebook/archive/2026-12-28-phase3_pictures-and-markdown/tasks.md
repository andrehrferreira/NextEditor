## 1. Implementation
- [x] 1.1 PNG, JPEG, GIF, BMP, ICO, TIFF, WebP and SVG open in their tab, with zoom (5664bd2; test_pictures.KindTest, test_pictures.ZoomTest, test_pictures.BrokenTest)
- [x] 1.2 The next and the previous picture of the folder, and a copy to the clipboard (1ca6c11; test_pictures.FolderOrderTest, test_pictures.CopyTest)
- [x] 1.3 GIF and WebP move (1ca6c11; test_pictures.MovingTest, test_pictures.PixelTest)
- [x] 1.4 Preview of Markdown in place or beside the text, with links, tables and pictures (c3dd730; test_preview.OpenTest, test_preview.BlockTest, test_preview.LinkTest)
- [x] 1.5 The text and its preview scroll together, and a double click goes to the line (c3dd730; test_preview.TogetherTest)
- [x] 1.6 Very long and broken texts do not hold the window (c3dd730, 1ca6c11; test_preview.HeavyTest)

## 2. Tail (docs + tests — check or waive with tailWaiver)
- [x] 2.1 Update or create documentation covering the implementation (user-visible change: a `rulebook changelog add` fragment, never CHANGELOG.md edits) (pictures-in-their-tab.md in .rulebook/changes, pictures-next-copy-and-play.md in .rulebook/changes, preview-of-markdown.md in .rulebook/changes)
- [x] 2.2 Write tests covering the new behavior (each line above names its test, or says that it has none)
- [x] 2.3 Run tests and confirm they pass (937 tests passed before the push of 5d581ca on 2026-12-28, zig-out/gate/push.log; three groups only the second time, see phase3_workbench-leftovers 1.5)
