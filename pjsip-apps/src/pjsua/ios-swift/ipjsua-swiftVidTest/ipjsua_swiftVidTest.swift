//
//  ipjsua_swiftVidTest.swift
//  ipjsua-swiftVidTest
//

import XCTest

final class ipjsua_swiftVidTest: XCTestCase {

    override func setUpWithError() throws {
        // Put setup code here. This method is called before the invocation of each test method in the class.

        // Add an interruption monitor to handle system alerts
        addUIInterruptionMonitor(withDescription: "Allow network permission") { (alert) -> Bool in
            print("UI alert: ", alert.description)
            if alert.buttons["Allow"].exists {
                alert.buttons["Allow"].tap()
                return true
            }
            if alert.buttons["OK"].exists {
                alert.buttons["OK"].tap()
                return true
            }
            return false
        }

        // In UI tests it is usually best to stop immediately when a failure occurs.
        continueAfterFailure = false

        // In UI tests it’s important to set the initial state - such as interface orientation - required for your tests before they run. The setUp method is a good place to do this.
    }

    override func tearDownWithError() throws {
        // Put teardown code here. This method is called after the invocation of each test method in the class.
    }

    func testVideo() throws {
        let app = startVideoCall()

        sleep(1)

        // Capture a screenshot of the entire screen
        let fullScreenshot = app.windows.firstMatch.screenshot()
        // Save the screenshot to a file
        saveScreenshot(image: fullScreenshot)
    }

#if TEST_BG
    /* Background tests: send the app to the background or lock the device,
     * bring it back, and check that the video is rendered again. Locking uses
     * a private XCUIDevice API. If it stops working, remove TEST_BG from
     * SWIFT_ACTIVE_COMPILATION_CONDITIONS to disable these tests. The app
     * enables its hooks for these tests when launched with -TEST_BG.
     */
    func testVideoBgHome() throws {
        let app = startVideoCall(["-TEST_BG"])
        checkVideoActive(app)
        let clear_cnt = videoClearCount(app)

        XCUIDevice.shared.press(.home)
        waitForBackground(app)
        sleep(3)

        app.activate()
        XCTAssertTrue(app.wait(for: .runningForeground, timeout: 10),
                      "App did not come back to the foreground")

        checkVideoResumed(app, clear_cnt: clear_cnt)
    }

    func testVideoBgLock() throws {
        let lock = NSSelectorFromString("pressLockButton")
        try XCTSkipUnless(XCUIDevice.shared.responds(to: lock),
                          "XCUIDevice has no pressLockButton")

        let app = startVideoCall(["-TEST_BG"])
        checkVideoActive(app)
        let clear_cnt = videoClearCount(app)

        XCUIDevice.shared.perform(lock)
        waitForBackground(app)
        sleep(3)

        /* The first press wakes the screen up, the second one unlocks it */
        XCUIDevice.shared.press(.home)
        if (!app.wait(for: .runningForeground, timeout: 3)) {
            XCUIDevice.shared.press(.home)
        }
        XCTAssertTrue(app.wait(for: .runningForeground, timeout: 10),
                      "App did not come back to the foreground")

        checkVideoResumed(app, clear_cnt: clear_cnt)
    }

    func waitForBackground(_ app: XCUIApplication) {
        let predicate = NSPredicate { _, _ in
            app.state == .runningBackground ||
            app.state == .runningBackgroundSuspended
        }
        let expectation = XCTNSPredicateExpectation(predicate: predicate,
                                                    object: nil)
        let result = XCTWaiter().wait(for: [expectation], timeout: 10)
        XCTAssertEqual(result, .completed, "App did not go to the background")
    }

    func videoClearCount(_ app: XCUIApplication) -> Int {
        return Int(app.staticTexts["vid_clear"].label) ?? -1
    }

    func videoRxPackets(_ app: XCUIApplication) -> Int {
        return Int(app.staticTexts["vid_rx"].label) ?? -1
    }

    /* Wait for the received video packet count to grow */
    func waitForRxPackets(_ app: XCUIApplication, _ msg: String) {
        let rx_pkt = videoRxPackets(app)
        let received = NSPredicate { _, _ in
            self.videoRxPackets(app) > rx_pkt
        }
        let result = XCTWaiter().wait(
                         for: [XCTNSPredicateExpectation(predicate: received,
                                                         object: nil)],
                         timeout: 10)
        XCTAssertEqual(result, .completed, "\(msg) (\(rx_pkt))")
    }

    /* Wait for the video window to be mostly colored */
    func waitForRendered(_ app: XCUIApplication) -> XCTWaiter.Result {
        let view = app.descendants(matching: .any)["vid_view"]
        let rendered = NSPredicate { _, _ in
            let ratio = self.colorRatio(view.screenshot().image)
            print("Video color ratio:", ratio)
            return ratio > 0.5
        }
        return XCTWaiter().wait(
                   for: [XCTNSPredicateExpectation(predicate: rendered,
                                                   object: nil)],
                   timeout: 10)
    }

    /* Check that the video is received and rendered before going to the
     * background, so that the test exercises resuming it.
     */
    func checkVideoActive(_ app: XCUIApplication) {
        waitForRxPackets(app, "No video packets received")
        XCTAssertEqual(waitForRendered(app), .completed,
                       "Video is not rendered")
    }

    /* Check that video packets are received again, and that the video is
     * rendered again. The app clears the video window when it becomes active
     * again, so the video shows only if the renderer draws new frames.
     */
    func checkVideoResumed(_ app: XCUIApplication, clear_cnt: Int) {
        /* The count shown may still be the one from before the app was
         * suspended, so require it to grow twice.
         */
        for _ in 0..<2 {
            waitForRxPackets(app, "No video packets received after resume")
        }

        let cleared = NSPredicate { _, _ in
            self.videoClearCount(app) > clear_cnt
        }
        var result = XCTWaiter().wait(
                         for: [XCTNSPredicateExpectation(predicate: cleared,
                                                         object: nil)],
                         timeout: 5)
        XCTAssertEqual(result, .completed, "Video window was not cleared")

        result = waitForRendered(app)

        let screenshot = app.windows.firstMatch.screenshot()
        let attachment = XCTAttachment(screenshot: screenshot)
        attachment.name = "Video after resume"
        attachment.lifetime = .keepAlways
        add(attachment)

        XCTAssertEqual(result, .completed, "Video did not resume")
    }

    /* Fraction of the image's pixels that are not black. The colorbar is
     * mostly colored, a cleared video window is all black.
     */
    func colorRatio(_ image: UIImage) -> Double {
        guard let cg_image = image.cgImage else { return 0 }
        let w = 64, h = 64
        var pixels = [UInt8](repeating: 0, count: w * h * 4)
        let info = CGImageAlphaInfo.noneSkipLast.rawValue
        let drawn = pixels.withUnsafeMutableBytes { buf -> Bool in
            guard let ctx = CGContext(data: buf.baseAddress, width: w,
                                      height: h, bitsPerComponent: 8,
                                      bytesPerRow: w * 4,
                                      space: CGColorSpaceCreateDeviceRGB(),
                                      bitmapInfo: info)
            else {
                return false
            }
            ctx.draw(cg_image, in: CGRect(x: 0, y: 0, width: w, height: h))
            return true
        }
        if (!drawn) { return 0 }

        var colored = 0
        for i in stride(from: 0, to: pixels.count, by: 4) {
            if (max(pixels[i], pixels[i + 1], pixels[i + 2]) > 64) {
                colored += 1
            }
        }
        return Double(colored) / Double(w * h)
    }
#endif

    // Make a video call to ourselves and wait for the video to appear
    func startVideoCall(_ args: [String] = []) -> XCUIApplication {
        // UI tests must launch the application that they test.
        let app = XCUIApplication()
        app.launchArguments += args
        app.launch()

        // Access the Destination text field
        let textField = app.textFields["sip:test@sip.pjsip.org"]

        // Type localhost into the text field
        textField.tap()
        textField.tap(withNumberOfTaps: 3, numberOfTouches: 1)
        let dest = "sip:localhost:5080"
        textField.typeText(dest)

        // Use XCTAssert to verify the text is correct
        XCTAssertEqual(textField.value as? String, dest)

        // Click "Make call" button
        print("Making video call")
        app.buttons["Make call"].tap()

        // Wait for video to appear
        let expectation = XCTestExpectation(description: "Wait for video")
        let label = app.staticTexts["Video"]
        waitForElement(label, timeout: 6)

        expectation.fulfill()

        // This is necessary to invoke UI interruption monitor above
        app.staticTexts["Video"].tap()

        return app
    }

    // Helper method to wait for an element to appear/exist
    func waitForElement(_ element: XCUIElement, timeout: TimeInterval)
    {
        let predicate = NSPredicate(format: "exists == 1")
        let expectation = XCTNSPredicateExpectation(predicate: predicate,
                                                    object: element)

        let result = XCTWaiter().wait(for: [expectation], timeout: timeout)
        XCTAssertEqual(result, .completed, "Element not found within " +
                                           "\(timeout) seconds")
    }

    func saveScreenshot(image: XCUIScreenshot) {
        let pngData = image.pngRepresentation
        let documentsDirectory = FileManager.default.urls(
                                 for: .documentDirectory,
                                 in: .userDomainMask).first!
        let fileURL = documentsDirectory.appendingPathComponent("screenshot.png")

        do {
            try pngData.write(to: fileURL)
            print("Screenshot saved to:", fileURL)
        } catch {
            XCTFail("Failed to save screenshot: \(error)")
        }
    }
/*
    func testLaunchPerformance() throws {
        if #available(macOS 10.15, iOS 13.0, tvOS 13.0, watchOS 7.0, *) {
            // This measures how long it takes to launch your application.
            measure(metrics: [XCTApplicationLaunchMetric()]) {
                XCUIApplication().launch()
            }
        }
    }
*/
}
