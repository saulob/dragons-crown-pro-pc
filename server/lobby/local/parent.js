// Ends this process with `parent`, the one that started it, so a test run that is killed leaves no lobby or bridge behind.
// Linux hands an orphan another parent; Windows keeps the old number, which then names no process.
export function exitWithParent(parent, end, { every = 1000 } = {}) {
  const alive = () => {
    if (process.ppid !== parent) return false;
    try {
      process.kill(parent, 0);
      return true;
    } catch (error) {
      return error.code === 'EPERM';
    }
  };
  setInterval(() => {
    if (!alive()) end();
  }, every).unref();
}
