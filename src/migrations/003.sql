-- SPDX-License-Identifier: BSD-3-Clause
-- Existing OpenLator schema, preserved from the Swift implementation.
ALTER TABLE import_queue ADD COLUMN preferred_system_id TEXT
    REFERENCES systems(id) ON DELETE SET NULL;
