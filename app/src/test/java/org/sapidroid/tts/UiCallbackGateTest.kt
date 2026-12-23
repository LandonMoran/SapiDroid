package org.sapidroid.tts

import java.util.concurrent.CountDownLatch
import java.util.concurrent.TimeUnit
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertTrue
import org.junit.Test

class UiCallbackGateTest {
    @Test fun runsQueuedCallbackBeforeClose() {
        val queue = ArrayDeque<Runnable>()
        val gate = UiCallbackGate { queue.addLast(it) }
        var runs = 0
        gate.post { runs++ }
        while (queue.isNotEmpty()) queue.removeFirst().run()
        assertEquals(1, runs)
    }

    @Test fun dropsQueuedAndLateCallbacksAfterClose() {
        val queue = ArrayDeque<Runnable>()
        val gate = UiCallbackGate { queue.addLast(it) }
        var runs = 0
        gate.post { runs++ }
        gate.close()
        while (queue.isNotEmpty()) queue.removeFirst().run()
        gate.post { runs++ }
        while (queue.isNotEmpty()) queue.removeFirst().run()
        assertEquals(0, runs)
        assertFalse(gate.isOpen)
    }

    @Test fun idleCallbackWaitsForActiveWork() {
        val release = CountDownLatch(1)
        val idle = CountDownLatch(1)
        val jobs = ActivityJobs { idle.countDown() }
        jobs.launch("lifecycle-test") { release.await() }
        jobs.close()
        assertFalse(idle.await(150, TimeUnit.MILLISECONDS))
        release.countDown()
        assertTrue(idle.await(2, TimeUnit.SECONDS))
    }
}
