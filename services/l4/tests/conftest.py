import shutil
import tempfile

import pytest

from test_l4 import make_cell


@pytest.fixture(scope="module")
def cell():
    run_dir = tempfile.mkdtemp(prefix="cell-", dir="/tmp")
    instance = make_cell(run_dir)
    yield instance
    instance.stop()
    shutil.rmtree(run_dir, ignore_errors=True)
