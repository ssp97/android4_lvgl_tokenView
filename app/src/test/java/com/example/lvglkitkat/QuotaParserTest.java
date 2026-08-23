package com.example.lvglkitkat;

import org.junit.Test;

import java.io.ByteArrayOutputStream;
import java.io.InputStream;

import static org.junit.Assert.assertEquals;
import static org.junit.Assert.assertFalse;
import static org.junit.Assert.assertTrue;

public final class QuotaParserTest {
    @Test
    public void codexWeeklyOnlyDoesNotInventSession() throws Exception {
        QuotaRepository.Snapshot snapshot = CodexQuotaProvider.parseUsage(
            fixture("codex_weekly_only.json"));
        assertEquals(QuotaRepository.MASK_WEEKLY, snapshot.presentMask);
        assertEquals(42, snapshot.weeklyUsed);
        assertEquals(1800000000000L, snapshot.weeklyResetsAt);
        assertEquals(-1, snapshot.sessionUsed);
    }

    @Test
    public void codexClassifiesByDurationAndClampsBounds() throws Exception {
        QuotaRepository.Snapshot snapshot = CodexQuotaProvider.parseUsage(
            fixture("codex_reversed_windows.json"));
        assertTrue((snapshot.presentMask & QuotaRepository.MASK_SESSION) != 0);
        assertTrue((snapshot.presentMask & QuotaRepository.MASK_WEEKLY) != 0);
        assertEquals(0, snapshot.sessionUsed);
        assertEquals(100, snapshot.weeklyUsed);
    }

    @Test
    public void openCodeMissingWindowStaysAbsentAndRateLimitIsFull() throws Exception {
        QuotaRepository.Snapshot snapshot = OpenCodeQuotaProvider.parseUsage(
            fixture("opencode_partial.json"));
        assertTrue((snapshot.presentMask & QuotaRepository.MASK_SESSION) != 0);
        assertFalse((snapshot.presentMask & QuotaRepository.MASK_WEEKLY) != 0);
        assertTrue((snapshot.presentMask & QuotaRepository.MASK_MONTHLY) != 0);
        assertEquals(37, snapshot.sessionUsed);
        assertEquals(100, snapshot.monthlyUsed);
        assertTrue(snapshot.sessionResetsAt > 0L);
    }

    @Test
    public void openCodeClampsEveryPercentage() throws Exception {
        QuotaRepository.Snapshot snapshot = OpenCodeQuotaProvider.parseUsage(
            fixture("opencode_bounds.json"));
        assertEquals(QuotaRepository.MASK_SESSION | QuotaRepository.MASK_WEEKLY |
            QuotaRepository.MASK_MONTHLY, snapshot.presentMask);
        assertEquals(0, snapshot.sessionUsed);
        assertEquals(100, snapshot.weeklyUsed);
        assertEquals(51, snapshot.monthlyUsed);
        assertEquals(1800000000000L, snapshot.sessionResetsAt);
    }

    private static String fixture(String name) throws Exception {
        InputStream input = QuotaParserTest.class.getResourceAsStream("/fixtures/" + name);
        if(input == null) throw new IllegalArgumentException("Missing fixture " + name);
        try {
            ByteArrayOutputStream output = new ByteArrayOutputStream();
            byte[] buffer = new byte[1024];
            int count;
            while((count = input.read(buffer)) >= 0) output.write(buffer, 0, count);
            return output.toString("UTF-8");
        }
        finally {
            input.close();
        }
    }
}
