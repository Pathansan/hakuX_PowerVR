package com.rfandango.haku_x.data

import org.junit.Assert.assertEquals
import org.junit.Assert.assertTrue
import org.junit.Test

class UpdatesVersionTest {
  private fun newer(a: String, b: String) {
    assertTrue("$a after $b", Updates.compareVersions(a, b) > 0)
    assertTrue("$b before $a", Updates.compareVersions(b, a) < 0)
  }

  @Test
  fun numbersThenLetters() {
    newer("1.10", "1.9")
    newer("1.3.0f", "1.3.0e")
    newer("1.3.0a", "1.3.0")
    newer("1.3.1", "1.3.0f")
    newer("1.3.0.1", "1.3.0")
  }

  @Test
  fun equal() {
    assertEquals(0, Updates.compareVersions("1.3.0f", "1.3.0f"))
    assertEquals(0, Updates.compareVersions("1.3", "1.3.0"))
    assertEquals(0, Updates.compareVersions("1.3.0-debug", "1.3.0"))
  }
}
