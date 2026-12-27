CREATE TABLE IF NOT EXISTS cs.saved_screen (
    owner_id text NOT NULL,
    id text NOT NULL,
    release_id text NOT NULL REFERENCES cs.release(id),
    summary json NOT NULL,
    details json NOT NULL,
    PRIMARY KEY (owner_id,id)
);
