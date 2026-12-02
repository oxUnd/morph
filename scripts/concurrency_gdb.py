"""Loaded by gdb only: show nbase mutex waiters and glibc owner thread IDs."""

import gdb


def report_waiters():
    for thread in gdb.selected_inferior().threads():
        thread.switch()
        frame = gdb.newest_frame()
        while frame:
            if frame.name() in ("nb_mutex_lock", "nb_mutex_trylock"):
                try:
                    mutex = frame.read_var("mutex")
                    owner = mutex.dereference()["mutex"]["__data"]["__owner"]
                    print(f"waiter LWP={thread.ptid[1]} nb_mutex={mutex} owner LWP={owner}")
                except (gdb.error, RuntimeError) as error:
                    print(f"waiter LWP={thread.ptid[1]}: owner unavailable: {error}")
                break
            frame = frame.older()


report_waiters()
