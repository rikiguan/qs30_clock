# SPDX-License-Identifier: CC0-1.0
from typing import Callable

import pytest
from pytest_embedded_idf.dut import IdfDut


@pytest.mark.supported_targets
@pytest.mark.preview_targets
@pytest.mark.generic
def test_clock_boot(
    dut: IdfDut, log_minimum_free_heap_size: Callable[..., None]
) -> None:
    dut.expect('QS30 clock firmware starting')
    log_minimum_free_heap_size()
