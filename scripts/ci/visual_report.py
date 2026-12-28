"""Check only recorded visual observations. Functional results stay in CTest."""

import json
from pathlib import Path
import sys
from xml.etree import ElementTree as ET


def report(log):
    suite = ET.Element("testsuite", name=log.stem)
    failures = 0
    with log.open(encoding="utf-8") as stream:
        for index, line in enumerate(stream, 1):
            row = json.loads(line)
            case = ET.SubElement(suite, "testcase", classname=row["source"],
                                 name=f'{index} {row["context"]}')
            if row["passed"] is not True:
                failures += 1
                ET.SubElement(case, "failure", message=row["expression"])
                print(f'FAIL {row["source"]} {row["context"]} {row["expression"]}')
    if not len(suite):
        raise ValueError(f"No visual observations in {log.name}")
    suite.set("tests", str(len(suite)))
    suite.set("failures", str(failures))
    ET.ElementTree(suite).write(log.with_suffix(".xml"), encoding="utf-8", xml_declaration=True)
    print(f"{log.stem}: {len(suite)} visual checks, {failures} failures")
    return int(failures != 0)


if __name__ == "__main__":
    sys.exit(report(Path(sys.argv[1])))
