"""vamos (amitools 0.8.1) with its lock-slot leak fixed, for running the m68k test programs.

amitools' LockManager never frees a lock key slot: LockKey.no_locks() returns True while locks remain,
_unregister_lock then frees through a `self.locks` attribute that does not exist, and sys_path_to_key_map is never
filled. After ~1024 Lock()/UnLock() pairs (stat(), directory walks) every Lock fails. The game indexes its data
drawer at startup (Data_List: ~1,500 files), so plain vamos cannot run it. This wrapper patches the two methods in
memory and runs vamos unchanged otherwise; the installed package is not modified.

  python3 amiga/tools/vamos.py [vamos options] -- program args...
"""
import sys

from amitools.vamos.lib.dos import LockManager as lm
from amitools.vamos.log import log_lock


def _no_locks(self):
    return not self.locks_by_baddr


def _register_lock(self, lock, _orig=lm.LockManager._register_lock):
    result = _orig(self, lock)
    if result is not None:
        key = self.keys[result.key]
        self.sys_path_to_key_map.setdefault(lock.sys_path, key)
    return result


def _unregister_lock(self, lock):
    log_lock.info("unregistered: %s" % lock)
    slot_id = lock.key
    lock_key = self.keys[slot_id]
    lock_key.del_lock(lock)
    if lock_key.no_locks():
        self.sys_path_to_key_map.pop(lock.sys_path, None)
        self.keys.free(slot_id)
    lock.free(self.alloc)


lm.LockKey.no_locks = _no_locks
lm.LockManager._register_lock = _register_lock
lm.LockManager._unregister_lock = _unregister_lock

if __name__ == '__main__':
    from amitools.tools.vamos import main
    sys.argv[0] = 'vamos'
    sys.exit(main())
