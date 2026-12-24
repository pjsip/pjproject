/*
 * Copyright (C) 2025-2026 Teluu Inc. (http://www.teluu.com)
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 2 of the License, or
 * (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program; if not, write to the Free Software
 * Foundation, Inc., 59 Temple Place, Suite 330, Boston, MA  02111-1307  USA
 */
package org.pjsip.pjsua2.app;

import org.junit.Assert;
import org.pjsip.pjsua2.*;
import org.pjsip.pjsua2.app.BuildConfig;

import java.io.File;
import java.util.HashMap;

import java.util.concurrent.TimeUnit;

import android.Manifest;
import android.app.Activity;
import android.content.Context;
import android.graphics.Bitmap;
import android.graphics.Color;
import android.graphics.Rect;
import android.os.Build;
import android.os.Environment;
import android.util.Log;
import android.util.SparseBooleanArray;
import android.view.View;
import android.widget.ListView;

import androidx.test.espresso.IdlingPolicies;
import androidx.test.espresso.IdlingRegistry;
import androidx.test.espresso.IdlingResource;
import androidx.test.espresso.NoMatchingViewException;
import androidx.test.ext.junit.rules.ActivityScenarioRule;
import androidx.test.ext.junit.runners.AndroidJUnit4;
import androidx.test.platform.app.InstrumentationRegistry;
import androidx.test.runner.lifecycle.ActivityLifecycleMonitorRegistry;
import androidx.test.runner.lifecycle.Stage;
import androidx.test.uiautomator.UiDevice;

import static androidx.test.espresso.action.ViewActions.click;
import static androidx.test.espresso.action.ViewActions.replaceText;
import static androidx.test.espresso.assertion.ViewAssertions.matches;
import static androidx.test.espresso.Espresso.onData;
import static androidx.test.espresso.Espresso.onView;
import static androidx.test.espresso.matcher.ViewMatchers.withId;
import static androidx.test.espresso.matcher.ViewMatchers.withText;
import static androidx.test.espresso.matcher.ViewMatchers.isDisplayed;
import static androidx.test.espresso.matcher.ViewMatchers.Visibility;
import static androidx.test.espresso.matcher.ViewMatchers.withEffectiveVisibility;
import static org.hamcrest.Matchers.anything;

import org.junit.After;
import org.junit.Before;
import org.junit.Rule;
import org.junit.Test;
import org.junit.runner.RunWith;
import static org.junit.Assert.*;

class Holder<T> {
    T value;
}

@RunWith(AndroidJUnit4.class)
public class Pjsua2Test {
    final static String TAG = "PJSUA2Test";
    final static int TIMEOUT_RESOURCE = 10;

    private UiDevice device;

    @Rule
    public ActivityScenarioRule<MainActivity> activityScenarioRule =
            new ActivityScenarioRule<>(MainActivity.class);

    @Before
    public void setup() {
        device = UiDevice.getInstance(InstrumentationRegistry.getInstrumentation());

        InstrumentationRegistry.getInstrumentation().getUiAutomation().grantRuntimePermission(
            InstrumentationRegistry.getInstrumentation().getTargetContext().getPackageName(),
            "android.permission.CAMERA"
        );
        InstrumentationRegistry.getInstrumentation().getUiAutomation().grantRuntimePermission(
            InstrumentationRegistry.getInstrumentation().getTargetContext().getPackageName(),
            "android.permission.RECORD_AUDIO"
        );

        Context appContext =
            InstrumentationRegistry.getInstrumentation().getTargetContext();
        assertEquals(BuildConfig.APPLICATION_ID, appContext.getPackageName());

        activityScenarioRule.getScenario().onActivity(activity -> {
            IdlingRegistry.getInstance().register(activity.getIdlingResource());
        });

        IdlingPolicies.setIdlingResourceTimeout(TIMEOUT_RESOURCE, TimeUnit.SECONDS);
    }

    @After
    public void unregisterIdlingResource() {
        activityScenarioRule.getScenario().onActivity(activity -> {
            IdlingRegistry.getInstance().unregister(activity.getIdlingResource());
        });
    }

    private static void checkIsDisplayed(final int viewId, final String viewName) {
        try {
            onView(withId(viewId)).check(matches(isDisplayed()));
        } catch (NoMatchingViewException e) {
            Assert.fail("View with ID R.id." + viewName + " was not found");
        }
    }

    public static void waitForView(final int viewId,
                                   final boolean isDisplayed) throws Exception
    {
        try {
            if (isDisplayed) {
                onView(withId(viewId)).check(matches(isDisplayed()));
            } else {
                onView(withId(viewId)).check(matches(
                              withEffectiveVisibility(Visibility.VISIBLE)));
            }
            return;
        } catch (NoMatchingViewException | AssertionError e) {
           Log.e(TAG, "Exception in waitForView " + e.getMessage());
        }

        throw new Exception("View with ID " + viewId + " not visible after " +
                            TIMEOUT_RESOURCE + " seconds");
    }
    private void takeScreenshot(final String fileName) throws Exception {
        UiDevice device = UiDevice.getInstance(
                                  InstrumentationRegistry.getInstrumentation());
        File path = new File(Environment.getExternalStoragePublicDirectory(
                             Environment.DIRECTORY_PICTURES).getAbsolutePath(),
                       "screenshots");
        if (!path.exists()) {
            if (!path.mkdirs()) {
                Log.e(TAG, "Failed to create "+ path.getAbsolutePath() +
                      " directory");
                return;
            }
        }
        Log.d(TAG, "Taking screenshot to : " + path.getAbsolutePath() +
              "//" + fileName);
        device.takeScreenshot(new File(path, fileName));
    }

    @Test
    public void addBuddy() throws Exception{
        String localUri = "sip:localhost";

        localUri += ":" + Integer.toString(BuildConfig.SIP_PORT);
        Log.d(TAG, "Starting addBuddy()");

        checkIsDisplayed(R.id.buttonAddBuddy, "buttonAddBuddy");

        activityScenarioRule.getScenario().onActivity(activity -> {
            activity.findViewById(R.id.buttonAddBuddy).setTag(BuildConfig.TEST_TAG);
        });
        onView(withId(R.id.buttonAddBuddy)).perform(click());

        Log.d(TAG, "Wait for the dialog to be shown");
        waitForView(R.id.editTextUri, true);

        Log.d(TAG, "Change the buddy URI");
        onView(withId(R.id.editTextUri)).perform(replaceText(localUri));

        Log.d(TAG, "Click confirm");
        onView(withText("OK")).perform(click());
        Log.d(TAG, "Done addBuddy()");
    }
    @Test
    public void callBuddy() throws Exception{
        Log.d(TAG, "Starting callBuddy()");
        makeVideoCall();
        try {
            takeScreenshot("make_call_sc.png");
        } catch (Exception e) {
            Log.e(TAG, e.getMessage());
        };
        Log.d(TAG, "Done callBuddy()");
    }

    /* Background test: during a video call, send the app to the background
     * with the Home button and bring it back, then turn the screen off and on.
     * Each time, check that the video resumes. The video surface is destroyed
     * in the background and created again on return, so the video shows only
     * if the renderer draws into the new surface.
     */
    @Test
    public void callBuddyBg() throws Exception {
        Log.d(TAG, "Starting callBuddyBg()");

        /* Hang up the call an earlier test may have left */
        hangupCall();
        makeVideoCall();
        checkVideo("before the background");

        device.pressHome();
        waitFor("the app to go to the background", () ->
                !BuildConfig.APPLICATION_ID.equals(
                    device.getCurrentPackageName()));
        Thread.sleep(3000);

        /* Bring the app back the way the launcher does */
        device.executeShellCommand(
            "am start -a android.intent.action.MAIN" +
            " -c android.intent.category.LAUNCHER -f 0x10200000 -n " +
            BuildConfig.APPLICATION_ID + "/.MainActivity");
        checkVideoResumed("after Home", "bg_home_sc.png");

        device.sleep();
        waitFor("the screen to turn off", () -> !device.isScreenOn());
        Thread.sleep(3000);

        device.wakeUp();
        /* Dismiss the lock screen, if there is one */
        device.executeShellCommand("wm dismiss-keyguard");
        checkVideoResumed("after the screen is on", "bg_screen_sc.png");

        hangupCall();
        Log.d(TAG, "Done callBuddyBg()");
    }

    interface Condition {
        boolean check() throws Exception;
    }

    private static void waitFor(String what, Condition cond) throws Exception
    {
        long end = System.currentTimeMillis() + TIMEOUT_RESOURCE * 1000;

        while (System.currentTimeMillis() < end) {
            if (cond.check())
                return;
            Thread.sleep(100);
        }
        fail("Timed out waiting for " + what);
    }

    private void checkVideoResumed(final String when, final String screenshot)
        throws Exception
    {
        waitFor("the call screen to come back " + when,
                () -> isCallActivityResumed());
        checkVideo(when);
        try {
            takeScreenshot(screenshot);
        } catch (Exception e) {
            Log.e(TAG, e.getMessage());
        };
    }

    /* Check that video packets are received, and that the incoming video is
     * shown. Right after the app comes back, the system may still show a
     * snapshot of the window from before, so the video has to stay shown for
     * two seconds.
     */
    private void checkVideo(final String when) throws Exception {
        final Holder<Long> pkt = new Holder<>();

        /* Start from a valid count, so that a failed read cannot pass for
         * growth.
         */
        waitFor("video statistics " + when, () -> {
            pkt.value = videoRxPackets();
            return pkt.value >= 0;
        });
        waitFor("video packets " + when, () -> videoRxPackets() > pkt.value);
        waitFor("the video to be shown " + when, () -> {
            double ratio = 0;
            for (int i = 0; i < 8; i++) {
                ratio = videoColorRatio();
                if (ratio <= 0.5) {
                    Log.d(TAG, "Video color ratio " + when + ": " + ratio);
                    return false;
                }
                Thread.sleep(250);
            }
            Log.d(TAG, "Video color ratio " + when + ": " + ratio);
            return true;
        });
    }

    private static void hangupCall() throws Exception {
        InstrumentationRegistry.getInstrumentation().runOnMainSync(() -> {
            if (MainActivity.currentCall != null) {
                try {
                    MainActivity.currentCall.hangup(new CallOpParam(true));
                } catch (Exception e) {
                    Log.e(TAG, "Hangup failed: " + e.getMessage());
                }
            }
        });
        waitFor("the call to end", () -> !hasCurrentCall());
    }

    /* MainActivity.currentCall is set and cleared on the main thread */
    private static boolean hasCurrentCall() {
        final Holder<Boolean> has = new Holder<>();
        InstrumentationRegistry.getInstrumentation().runOnMainSync(() -> {
            has.value = MainActivity.currentCall != null;
        });
        return has.value;
    }

    private static boolean isCallActivityResumed() {
        final Holder<Boolean> resumed = new Holder<>();
        resumed.value = false;
        InstrumentationRegistry.getInstrumentation().runOnMainSync(() -> {
            for (Activity a : ActivityLifecycleMonitorRegistry.getInstance()
                                  .getActivitiesInStage(Stage.RESUMED))
            {
                if (a instanceof CallActivity)
                    resumed.value = true;
            }
        });
        return resumed.value;
    }

    /* Video packets received by the call shown in the call screen */
    private static long videoRxPackets() {
        final Holder<Long> pkt = new Holder<>();
        pkt.value = -1L;
        InstrumentationRegistry.getInstrumentation().runOnMainSync(() -> {
            Call call = MainActivity.currentCall;
            if (call == null)
                return;
            try {
                /* The RTCP stats refer to memory owned by stat, so keep it
                 * alive until they are read.
                 */
                StreamStat stat = call.getStreamStat(call.vidGetStreamIdx());
                pkt.value = stat.getRtcp().getRxStat().getPkt();
                stat.delete();
            } catch (Exception e) {
                Log.e(TAG, "Getting stream stat failed: " + e.getMessage());
            }
        });
        return pkt.value;
    }

    /* Fraction of the incoming video view's pixels that are strongly colored.
     * Most of the colorbar is; an empty surface is black.
     */
    private static double videoColorRatio() {
        final Rect rect = new Rect();
        Bitmap bmp;
        int colored = 0, total = 0;

        InstrumentationRegistry.getInstrumentation().runOnMainSync(() -> {
            for (Activity a : ActivityLifecycleMonitorRegistry.getInstance()
                                  .getActivitiesInStage(Stage.RESUMED))
            {
                View v = a.findViewById(R.id.surfaceIncomingVideo);
                if (v != null && v.isShown()) {
                    int[] loc = new int[2];
                    v.getLocationOnScreen(loc);
                    rect.set(loc[0], loc[1], loc[0] + v.getWidth(),
                             loc[1] + v.getHeight());
                }
            }
        });
        if (rect.isEmpty())
            return 0;

        bmp = InstrumentationRegistry.getInstrumentation().getUiAutomation()
                                     .takeScreenshot();
        if (bmp == null)
            return 0;
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.O &&
            bmp.getConfig() == Bitmap.Config.HARDWARE)
        {
            Bitmap copy = bmp.copy(Bitmap.Config.ARGB_8888, false);
            bmp.recycle();
            if (copy == null)
                return 0;
            bmp = copy;
        }

        for (int y = rect.top; y < Math.min(rect.bottom, bmp.getHeight());
             y += rect.height() / 32 + 1)
        {
            for (int x = rect.left; x < Math.min(rect.right, bmp.getWidth());
                 x += rect.width() / 32 + 1)
            {
                int c = bmp.getPixel(x, y);
                int max = Math.max(Color.red(c),
                                   Math.max(Color.green(c), Color.blue(c)));
                int min = Math.min(Color.red(c),
                                   Math.min(Color.green(c), Color.blue(c)));
                if (max - min > 100)
                    colored++;
                total++;
            }
        }
        bmp.recycle();
        return total > 0 ? (double)colored / total : 0;
    }

    /* Select the first buddy, call it, and wait for the incoming video */
    private void makeVideoCall() throws Exception {
        ListView listView;
        final Holder<ListView> lvHolder = new Holder<>();

        String localUri = "sip:localhost";
        localUri += ":" + Integer.toString(BuildConfig.SIP_PORT);

        checkIsDisplayed(R.id.listViewBuddy, "listViewBuddy");

        onData(anything())
            .inAdapterView(withId(R.id.listViewBuddy))
            .atPosition(0)
            .perform(click());

        // Retrieve the ListView and the checked item position
        activityScenarioRule.getScenario().onActivity(activity -> {
            lvHolder.value = activity.findViewById(R.id.listViewBuddy);
        });
        listView = lvHolder.value;
        assert(listView != null);
        listView.setTag(BuildConfig.TEST_TAG);

        int checkedPosition = listView.getCheckedItemPosition();
        SparseBooleanArray checkedItems = listView.getCheckedItemPositions();
        if (checkedItems != null) {
            for (int i=0; i<checkedItems.size(); i++) {
                if (checkedItems.valueAt(i)) {
                    String item = listView.getAdapter().getItem(
                                             checkedItems.keyAt(i)). toString();
                }
            }
        }
        assertTrue("No item is checked",
                   checkedPosition != ListView.INVALID_POSITION);

        //Get the text of the checked item
        HashMap<String, String> checkedBuddy = (HashMap<String, String>)
                                 listView.getAdapter().getItem(checkedPosition);

        String checkedURI = checkedBuddy.get("uri");

        Log.d(TAG, "Selected URI is: " + checkedURI);
        assertEquals(localUri, checkedURI);

        checkIsDisplayed(R.id.buttonCall, "buttonCall");
        activityScenarioRule.getScenario().onActivity(activity -> {
            activity.findViewById(R.id.buttonCall).setTag(BuildConfig.TEST_TAG);
        });
        onView(withId(R.id.buttonCall)).perform(click());

        Log.d(TAG, "Wait for the incoming video to be shown");
        waitForView(R.id.surfaceIncomingVideo, false);

        onView(withId(R.id.surfaceIncomingVideo))
              .check(matches(withEffectiveVisibility(Visibility.VISIBLE)));
    }

}
