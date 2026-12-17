"""What the recompiler needs to know about this particular game."""
EXE_NAME = "giant.exe"
TITLE = "Industry Giant"
# The 2018 Steam compatibility patch (by Rafal Cyran) is code added to giant.exe in a second
# .text section. It looks its Windows functions up itself at start-up from an import table of
# its own; this dword holds that table's address. Its entries are lifted like normal imports, so
# GetProcAddress hands the patch our entry points.
EXTRA_IMPORT_DESC_PTRS = [0x60b2c0]
