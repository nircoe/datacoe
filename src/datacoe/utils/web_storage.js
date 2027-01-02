#if DISABLE_EXCEPTION_CATCHING && !WASM_EXCEPTIONS
error('datacoe needs C++ exceptions: add -fwasm-exceptions or -fexceptions to the compile and link flags of the whole game');
#endif
#if WASMFS
error("datacoe can't store saves with -sWASMFS: remove it from the link flags of the game");
#endif

addToLibrary({
  $DATACOE__deps: ['$FS', '$PATH', '$PATH_FS', '$UTF8ToString'],
  $DATACOE__postset: 'addOnPreRun(() => DATACOE.load());',
  $DATACOE: {
    // Null means blocked. It's set only after every save was read, because a game that starts without its saves
    // would write a new one over them. So one storage failure stops all writes until the page is loaded again.
    db: null,
    blockedPaths: new Set(),

    load() {
      const dependency = 'datacoe saves';
      let db, timer, finished = false;
      const finish = (error) => {
        if (finished) return;
        finished = true;
        clearTimeout(timer);
        if (error) {
          console.error("datacoe: can't load the saves, nothing will be stored on this page:", error);
          db?.close();
        } else {
          DATACOE.db = db;
        }
        removeRunDependency(dependency);
      };

      addRunDependency(dependency);
      timer = setTimeout(() => finish(new Error('the browser did not answer in 10 seconds')), 10000);
      try {
        // Changing the database name, the store name or the keys loses the saves players already have
        const request = indexedDB.open('datacoe', 1);
        request.onupgradeneeded = () => request.result.createObjectStore('saves');
        request.onerror = () => finish(request.error);
        request.onsuccess = () => {
          db = request.result;
          if (finished) {
            db.close();
            return;
          }
          try {
            const transaction = db.transaction('saves', 'readonly');
            const store = transaction.objectStore('saves');
            const paths = store.getAllKeys();
            const contents = store.getAll();
            transaction.onabort = () => finish(transaction.error);
            transaction.oncomplete = () => {
              if (finished) return;
              paths.result.forEach((path, i) => DATACOE.loadFile(path, contents.result[i]));
              finish();
            };
          } catch (error) {
            finish(error);
          }
        };
      } catch (error) {
        finish(error);
      }
    },

    loadFile(path, contents) {
      if (!(typeof path === 'string' && PATH_FS.resolve(path) === path && path.startsWith('/datacoe/'))) {
        console.error(`datacoe: not restoring ${path}, it is not a datacoe save path`);
        return;
      }
      try {
        FS.mkdirTree(PATH.dirname(path));
        FS.writeFile(path, contents, { canOwn: true });
      } catch (error) {
        console.error(`datacoe: can't load ${path}, it will not be changed on this page:`, error);
        // Without this the save looks missing, and the game's next save would replace the stored one
        DATACOE.blockedPaths.add(path);
        try {
          FS.unlink(path);
        } catch {}
      }
    },

    key: (path) => PATH_FS.resolve(UTF8ToString(path)),

    available: (key) => DATACOE.db !== null && !DATACOE.blockedPaths.has(key),

    sync(key) {
      if (!DATACOE.available(key)) return 0;
      try {
        let contents = null;
        try {
          contents = FS.readFile(key);
        } catch (error) {
          if (error.errno !== {{{ cDefs.ENOENT }}}) throw error;
        }
        // Leaving the page drops writes that aren't done yet, so each one has to finish fast. 'strict' waits for the
        // disk on every write, and without commit() a write can't finish once the page is gone.
        const transaction = DATACOE.db.transaction('saves', 'readwrite', { durability: 'relaxed' });
        transaction.onabort = () => console.error(`datacoe: can't store the change to ${key}:`, transaction.error);
        const store = transaction.objectStore('saves');
        if (contents) store.put(contents, key);
        else store.delete(key);
        transaction.commit();
        return 1;
      } catch (error) {
        console.error(`datacoe: can't store the change to ${key}, nothing more will be stored on this page:`, error);
        DATACOE.db = null;
        return 0;
      }
    },
  },

  datacoe_web_available__deps: ['$DATACOE'],
  datacoe_web_available__proxy: 'sync',
  datacoe_web_available__sig: 'ip',
  datacoe_web_available: (path) => DATACOE.available(DATACOE.key(path)) ? 1 : 0,

  datacoe_web_sync__deps: ['$DATACOE'],
  datacoe_web_sync__proxy: 'sync',
  datacoe_web_sync__sig: 'ip',
  datacoe_web_sync: (path) => DATACOE.sync(DATACOE.key(path)),
});
