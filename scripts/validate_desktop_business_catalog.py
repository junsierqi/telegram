"""Verify the reproducible source-pinned Business configuration catalog."""
from import_desktop_business_catalog import main

if __name__=='__main__':
    import sys
    if '--verify-only'not in sys.argv:sys.argv.append('--verify-only')
    main()
