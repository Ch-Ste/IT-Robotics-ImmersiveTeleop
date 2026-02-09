# 1. Confirm where you are
pwd

# 2. Show what Makefile is actually there
ls -la Makefile

# 3. Show if Make can see ANY targets
make -p -n 2>/dev/null | grep "^install:"

# 4. Show the raw bytes around the install line to check for hidden characters
cat -A Makefile | grep -n "install"

# 5. Show what Make thinks the file contains
make -d install 2>&1 | head -40