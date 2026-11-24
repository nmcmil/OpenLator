-- SPDX-License-Identifier: BSD-3-Clause
-- Existing OpenLator schema, preserved from the Swift implementation.
CREATE TABLE image_thumbnails (
    id TEXT PRIMARY KEY,
    artwork_id TEXT NOT NULL REFERENCES artwork(id) ON DELETE CASCADE,
    relative_path TEXT NOT NULL UNIQUE,
    pixel_width INTEGER NOT NULL,
    pixel_height INTEGER NOT NULL,
    created_at REAL NOT NULL,
    UNIQUE (artwork_id, pixel_width, pixel_height)
);
