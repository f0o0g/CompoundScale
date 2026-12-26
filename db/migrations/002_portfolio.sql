CREATE TABLE IF NOT EXISTS cs.portfolio (
  owner_id text NOT NULL,
  section text NOT NULL CHECK (section IN ('watch','ledger')),
  revision bigint NOT NULL CHECK (revision >= 1),
  payload jsonb NOT NULL CHECK (jsonb_typeof(payload) = 'object'),
  updated_at timestamptz NOT NULL DEFAULT now(),
  PRIMARY KEY (owner_id,section)
);
