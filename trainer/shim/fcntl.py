# Windows stand-in: liltts locks a split with fcntl.flock; a single run needs no lock.
LOCK_EX = 2; LOCK_NB = 4; LOCK_UN = 8; LOCK_SH = 1
def flock(handle, flags): pass
