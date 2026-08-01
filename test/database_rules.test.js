const fs = require("fs");
const path = require("path");

const {
  assertFails,
  assertSucceeds,
  initializeTestEnvironment,
} = require("@firebase/rules-unit-testing");
const { get, ref, set, update } = require("firebase/database");

const projectRoot = path.resolve(__dirname, "..");
const rules = fs.readFileSync(
  path.join(projectRoot, "SmartHomeSystem/config/firebase_database.rules.example.json"),
  "utf8",
);

const validCamera = {
  rtspUrl: "rtsp://cam.example/live",
  updatedBy: "admin_1",
  updatedAtEpochMs: 1,
};

describe("Realtime Database room camera rules", () => {
  let testEnv;
  let adminDb;
  let memberDb;

  before(async () => {
    testEnv = await initializeTestEnvironment({
      projectId: "demo-smart-home",
      database: {
        host: "127.0.0.1",
        port: 9000,
        rules,
      },
    });
  });

  beforeEach(async () => {
    await testEnv.clearDatabase();
    await testEnv.withSecurityRulesDisabled(async (context) => {
      await set(ref(context.database(), "homes/home_1"), {
        members: {
          admin_1: { role: "device_admin" },
          member_1: { role: "home_member" },
        },
        rooms: { living: "Living room" },
      });
    });
    adminDb = testEnv.authenticatedContext("admin_1").database();
    memberDb = testEnv.authenticatedContext("member_1").database();
  });

  after(async () => {
    await testEnv.cleanup();
  });

  function cameraRef(database, roomId) {
    return ref(database, `homes/home_1/roomCameras/${roomId}`);
  }

  it("allows members to read and only device admins to write a room camera", async () => {
    await assertSucceeds(get(cameraRef(memberDb, "living")));
    await assertFails(set(cameraRef(memberDb, "living"), validCamera));
    await assertSucceeds(set(cameraRef(adminDb, "living"), validCamera));
  });

  it("rejects non-rtsp, mismatched uid, overlong, and nonexistent-room records", async () => {
    await assertFails(set(cameraRef(adminDb, "living"), {
      ...validCamera,
      rtspUrl: "http://bad",
    }));
    await assertFails(set(cameraRef(adminDb, "living"), {
      ...validCamera,
      updatedBy: "member_1",
    }));
    await assertFails(set(cameraRef(adminDb, "living"), {
      ...validCamera,
      rtspUrl: `rtsp://${"a".repeat(2049)}`,
    }));
    await assertFails(set(cameraRef(adminDb, "missing"), validCamera));
  });

  it("allows a device admin to delete a room and its camera atomically", async () => {
    await testEnv.withSecurityRulesDisabled(async (context) => {
      await set(cameraRef(context.database(), "living"), validCamera);
    });
    await assertSucceeds(update(ref(adminDb), {
      "homes/home_1/rooms/living": null,
      "homes/home_1/roomCameras/living": null,
    }));
  });
});
