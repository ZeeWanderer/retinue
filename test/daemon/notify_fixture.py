#!/usr/bin/env python3
"""Record notify-send invocations inside the private service test."""
import json
import os
import sys

with open(os.environ["NOTIFICATION_RECORD"], "a", encoding="utf-8") as log:
    print(json.dumps(sys.argv[1:]), file=log)
