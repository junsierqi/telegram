from __future__ import annotations

import unicodedata


def profile_full_name(first_name: str, last_name: str) -> str:
    """Validate canonical self-profile parts without guessing a legacy split."""
    for name, minimum in ((first_name, 1), (last_name, 0)):
        if (not isinstance(name, str) or not minimum <= len(name) <= 64
                or name != name.strip()
                or any(unicodedata.category(char) in ("Cc", "Cs") for char in name)):
            raise ValueError("Invalid profile name part")
    return first_name + (" " + last_name if last_name else "")
