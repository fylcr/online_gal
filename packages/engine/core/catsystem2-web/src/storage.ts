import type { Engine, PersistedSaveRecord, PersistedSaveStore } from "./upstream.js";

const DATABASE = "catsystem2-web";
const ROOT_STORE = "saves";

function namespacePairs(
  oldNamespace: string,
  newNamespace: string,
): readonly (readonly [string, string])[] {
  return [
    [oldNamespace, newNamespace],
    [`${oldNamespace}:native-files`, `${newNamespace}:native-files`],
    [`${oldNamespace}:native-platform`, `${newNamespace}:native-platform`],
  ];
}

function isRecord(value: unknown): value is PersistedSaveRecord {
  if (!value || typeof value !== "object") return false;
  const record = value as Record<string, unknown>;
  return (
    typeof record.key === "string" &&
    typeof record.namespace === "string" &&
    (typeof record.slot === "string" || typeof record.slot === "number") &&
    typeof record.date === "number"
  );
}

/** Re-keys upstream save records without replacing data already saved in the new namespace. */
export function rekeyLegacyStorageRecords(
  records: readonly PersistedSaveRecord[],
  oldNamespace: string,
  newNamespace: string,
): readonly PersistedSaveRecord[] {
  const pairs = namespacePairs(oldNamespace, newNamespace);
  const targets = new Set(pairs.map(([, target]) => target));
  const keys = new Set(
    records
      .filter((record) => targets.has(record.namespace))
      .map((record) => record.key),
  );
  const migrated: PersistedSaveRecord[] = [];
  for (const record of records) {
    const pair = pairs.find(([source]) => source === record.namespace);
    if (!pair) continue;
    const [, target] = pair;
    const key = `${target}:${record.slot}`;
    if (keys.has(key)) continue;
    keys.add(key);
    migrated.push({ ...record, key, namespace: target });
  }
  return migrated;
}

function openDatabase(): Promise<IDBDatabase> {
  return new Promise((resolve, reject) => {
    const request = indexedDB.open(DATABASE);
    request.onupgradeneeded = () => {
      if (!request.result.objectStoreNames.contains(ROOT_STORE))
        request.result.createObjectStore(ROOT_STORE, { keyPath: "key" });
    };
    request.onsuccess = () => resolve(request.result);
    request.onerror = () => reject(request.error);
  });
}

function migrateRecords(db: IDBDatabase, oldNamespace: string, newNamespace: string) {
  return new Promise<readonly PersistedSaveRecord[]>((resolve, reject) => {
    const transaction = db.transaction(ROOT_STORE, "readwrite");
    const store = transaction.objectStore(ROOT_STORE);
    const request = store.getAll();
    let records: PersistedSaveRecord[] = [];
    request.onsuccess = () => {
      records = request.result.filter(isRecord);
      const migrated = rekeyLegacyStorageRecords(
        records,
        oldNamespace,
        newNamespace,
      );
      for (const record of migrated) store.put(record);
      records = [...records, ...migrated];
    };
    request.onerror = () => {
      try {
        transaction.abort();
      } catch {
        reject(request.error);
      }
    };
    transaction.oncomplete = () => resolve(records);
    transaction.onerror = () => reject(transaction.error ?? request.error);
    transaction.onabort = () => reject(transaction.error ?? request.error);
  });
}

function refreshStore(
  store: PersistedSaveStore | undefined,
  namespace: string,
  records: readonly PersistedSaveRecord[],
): void {
  if (!store) return;
  store.namespace = namespace;
  store.records.clear();
  for (const record of records) {
    if (record.namespace === namespace) store.records.set(record.slot, record);
  }
}

/**
 * Copies records from the verified pre-header identity namespace to the stable
 * host game namespace. This runs only when a user explicitly restores a v1 slot.
 */
export async function migrateLegacyStorageNamespace(
  engine: Engine,
  oldNamespace: string,
  newNamespace: string,
): Promise<void> {
  if (oldNamespace === newNamespace) return;
  const database = await openDatabase();
  try {
    const records = await migrateRecords(database, oldNamespace, newNamespace);
    refreshStore(engine.saves, newNamespace, records);
    refreshStore(
      engine.nativeStorage?.store,
      `${newNamespace}:native-files`,
      records,
    );
    refreshStore(
      engine.nativeStorage?.platformStore,
      `${newNamespace}:native-platform`,
      records,
    );
    try {
      const previous = localStorage.getItem(
        `catsystem2:${oldNamespace}:settings`,
      );
      const currentKey = `catsystem2:${newNamespace}:settings`;
      if (previous !== null && localStorage.getItem(currentKey) === null)
        localStorage.setItem(currentKey, previous);
    } catch {
      // Settings migration is best-effort; save records are already committed.
    }
  } finally {
    database.close();
  }
}
