package com.example.smart_home_mobile_app.ui;

import android.app.Activity;
import android.content.Context;

import com.example.smart_home_mobile_app.BuildConfig;
import com.example.smart_home_mobile_app.R;
import com.example.smart_home_mobile_app.auth.AuthCallback;
import com.example.smart_home_mobile_app.auth.AuthCoordinator;
import com.example.smart_home_mobile_app.auth.AuthResult;
import com.example.smart_home_mobile_app.auth.AuthUser;
import com.example.smart_home_mobile_app.auth.FirebaseAuthAdapter;
import com.example.smart_home_mobile_app.auth.GoogleCredentialSignIn;
import com.example.smart_home_mobile_app.auth.SecureSessionStore;
import com.example.smart_home_mobile_app.camera.RoomCameraAccess;
import com.example.smart_home_mobile_app.data.HomeUiState;
import com.example.smart_home_mobile_app.data.LoadStatus;
import com.example.smart_home_mobile_app.data.RoomSummary;
import com.example.smart_home_mobile_app.firebase.FirebaseBootstrap;
import com.example.smart_home_mobile_app.firebase.FirebaseRealtimeGateway;
import com.example.smart_home_mobile_app.firebase.FirebaseServices;
import com.example.smart_home_mobile_app.firebase.Subscription;
import com.example.smart_home_mobile_app.repository.CommandRepository;
import com.example.smart_home_mobile_app.repository.DeviceRepository;
import com.example.smart_home_mobile_app.repository.HomeIdStore;
import com.example.smart_home_mobile_app.repository.HomeManagementRepository;
import com.example.smart_home_mobile_app.repository.HomeRepository;
import com.example.smart_home_mobile_app.repository.RoomRepository;
import com.example.smart_home_mobile_app.repository.RoomCameraRepository;
import com.example.smart_home_mobile_app.repository.UserHomesRepository;
import com.example.smart_home_mobile_app.repository.UserHomesRepository.HomeListItem;
import com.example.smart_home_mobile_app.notifications.PushTokenRegistrar;

import com.google.firebase.database.FirebaseDatabase;

import java.util.ArrayList;
import java.util.Arrays;
import java.util.HashSet;
import java.util.LinkedHashMap;
import java.util.Locale;
import java.util.List;
import java.util.Map;
import java.util.Set;

/**
 * Owns all mutable app state and business wiring. Views subscribe with
 * {@link #addListener} and re-read the getters on {@link Listener#onControllerStateChanged()}.
 */
public class SmartHomeAppController {
    public interface Listener {
        void onControllerStateChanged();
    }

    public interface HomeActionCallback {
        void onResult(String value, String errorMessage);
    }

    public interface CameraActionCallback {
        /** {@code errorMessage} is null on success. */
        void onResult(String errorMessage);
    }

    private static final Set<String> ACCESS_COMMANDS =
            new HashSet<>(Arrays.asList("unlock", "open_door"));

    private final HomeIdStore homeIdStore;
    private final Context applicationContext;
    private final Labels labels;
    private AuthCoordinator authCoordinator;
    private FirebaseAuthAdapter firebaseAuthAdapter;
    private HomeRepository homeRepository;
    private CommandRepository commandRepository;
    private RoomRepository roomRepository;
    private RoomCameraRepository roomCameraRepository;
    private DeviceRepository deviceRepository;
    private HomeManagementRepository homeManagementRepository;
    private UserHomesRepository userHomesRepository;
    private FirebaseDatabase provisionDatabase;
    private Subscription homeSubscription;
    private Subscription userHomesSubscription;

    private final List<Listener> listeners = new ArrayList<>();
    private final List<String> homeIds = new ArrayList<>();
    private final Map<String, String> homeNames = new LinkedHashMap<>();

    private AuthUiState authState = new AuthUiState(AuthStatus.LOADING);
    private HomeUiState homeState = new HomeUiState();
    private String selectedHomeId;
    private String commandMessage;

    public SmartHomeAppController(Context context) {
        applicationContext = context.getApplicationContext();
        homeIdStore = new HomeIdStore(context);
        labels = Labels.from(context);
        homeIds.addAll(homeIdStore.load());
        try {
            FirebaseServices services = FirebaseBootstrap.initialize(context);
            provisionDatabase = services.database;
            FirebaseAuthAdapter adapter = new FirebaseAuthAdapter(services.auth,
                    FirebaseAuthAdapter.Messages.from(context));
            firebaseAuthAdapter = adapter;
            authCoordinator = new AuthCoordinator(adapter, new SecureSessionStore(context));
            FirebaseRealtimeGateway gateway = new FirebaseRealtimeGateway(services.database);
            homeRepository = new HomeRepository(gateway, HomeRepository.Messages.from(context));
            commandRepository = new CommandRepository(gateway);
            roomRepository = new RoomRepository(gateway);
            roomCameraRepository = new RoomCameraRepository(gateway);
            deviceRepository = new DeviceRepository(gateway);
            homeManagementRepository = new HomeManagementRepository(services.auth, services.database,
                    HomeManagementRepository.Messages.from(context));
            userHomesRepository = new UserHomesRepository(gateway);
            AuthUser restored = authCoordinator.restoredUser();
            if (restored == null) {
                authState = new AuthUiState(AuthStatus.SIGNED_OUT);
            } else {
                onAuthenticated(restored);
            }
        } catch (Throwable error) {
            authState = new AuthUiState(AuthStatus.CONFIG_REQUIRED, null, error.getMessage());
        }
    }

    public void addListener(Listener listener) {
        listeners.add(listener);
    }

    public void removeListener(Listener listener) {
        listeners.remove(listener);
    }

    private void notifyListeners() {
        for (Listener listener : new ArrayList<>(listeners)) {
            listener.onControllerStateChanged();
        }
    }

    public AuthUiState authState() {
        return authState;
    }

    public HomeUiState homeState() {
        return homeState;
    }

    public List<String> homeIds() {
        return homeIds;
    }

    public List<HomeListItem> homeListItems() {
        ArrayList<HomeListItem> items = new ArrayList<>();
        for (String homeId : homeIds) {
            items.add(new HomeListItem(homeId, displayNameForHome(homeId)));
        }
        return items;
    }

    public String selectedHomeId() {
        return selectedHomeId;
    }

    public String commandMessage() {
        return commandMessage;
    }

    /** Raw Realtime Database used by the QR provisioning request writer; null until configured. */
    public FirebaseDatabase provisionDatabase() {
        return provisionDatabase;
    }

    public boolean canConfigureRoomCamera() {
        return homeState.snapshot != null
                && RoomCameraAccess.canConfigure(homeState.snapshot.home.role);
    }

    public void signIn(String email, String password) {
        if (authCoordinator == null) {
            authState = new AuthUiState(AuthStatus.CONFIG_REQUIRED, null, labels.firebaseNotReady);
            notifyListeners();
            return;
        }
        authState = new AuthUiState(AuthStatus.LOADING);
        notifyListeners();
        authCoordinator.signIn(email, password, this::handleAuthResult);
    }

    public void register(String email, String password) {
        if (authCoordinator == null) {
            authState = new AuthUiState(AuthStatus.CONFIG_REQUIRED, null, labels.firebaseNotReady);
            notifyListeners();
            return;
        }
        authState = new AuthUiState(AuthStatus.LOADING);
        notifyListeners();
        authCoordinator.register(email, password, this::handleAuthResult);
    }

    public void signInWithGoogle(Activity activity) {
        if (authCoordinator == null || firebaseAuthAdapter == null) {
            authState = new AuthUiState(AuthStatus.CONFIG_REQUIRED, null, labels.firebaseNotReady);
            notifyListeners();
            return;
        }
        String webClientId = BuildConfig.GOOGLE_WEB_CLIENT_ID.trim();
        if (webClientId.isEmpty()) {
            authState = new AuthUiState(AuthStatus.ERROR, null, labels.googleNotConfigured);
            notifyListeners();
            return;
        }
        authState = new AuthUiState(AuthStatus.LOADING);
        notifyListeners();
        FirebaseAuthAdapter adapter = firebaseAuthAdapter;
        authCoordinator.signInWithProvider(
                onResult -> new GoogleCredentialSignIn(webClientId).start(
                        activity,
                        idToken -> adapter.signInWithGoogleIdToken(idToken, onResult),
                        message -> onResult.onResult(new AuthResult.Failure(message))),
                this::handleAuthResult);
    }

    /**
     * GitHub sign-in runs through Firebase's generic OAuth provider, so unlike Google and
     * Facebook there is no token to hand over: the adapter drives the whole Activity trip.
     */
    public void signInWithGitHub(Activity activity) {
        if (authCoordinator == null || firebaseAuthAdapter == null) {
            authState = new AuthUiState(AuthStatus.CONFIG_REQUIRED, null, labels.firebaseNotReady);
            notifyListeners();
            return;
        }
        authState = new AuthUiState(AuthStatus.LOADING);
        notifyListeners();
        FirebaseAuthAdapter adapter = firebaseAuthAdapter;
        authCoordinator.signInWithProvider(
                onResult -> adapter.signInWithGitHub(activity, onResult),
                this::handleAuthResult);
    }

    /** Links GitHub to the signed-in account while preserving that account on failure. */
    public void linkGitHub(Activity activity, AuthCallback callback) {
        if (firebaseAuthAdapter == null) {
            callback.onResult(new AuthResult.Failure(labels.firebaseNotReady));
            return;
        }
        firebaseAuthAdapter.linkGitHub(activity, result -> {
            if (result instanceof AuthResult.Success) {
                onAuthenticated(((AuthResult.Success) result).user);
            }
            callback.onResult(result);
        });
    }

    public void signInWithFacebookAccessToken(String accessToken) {
        if (authCoordinator == null || firebaseAuthAdapter == null) {
            authState = new AuthUiState(AuthStatus.CONFIG_REQUIRED, null, labels.firebaseNotReady);
            notifyListeners();
            return;
        }
        if (accessToken == null || accessToken.trim().isEmpty()) {
            reportAuthFailure(labels.fbNoToken);
            return;
        }
        FirebaseAuthAdapter adapter = firebaseAuthAdapter;
        authState = new AuthUiState(AuthStatus.LOADING);
        notifyListeners();
        authCoordinator.signInWithProvider(
                onResult -> adapter.signInWithFacebookAccessToken(accessToken, onResult),
                this::handleAuthResult);
    }

    public void reportAuthFailure(String message) {
        authState = new AuthUiState(AuthStatus.ERROR, null, message);
        notifyListeners();
    }

    public void logout() {
        cancelHomeSubscription();
        cancelUserHomesSubscription();
        if (authCoordinator != null) authCoordinator.logout();
        authState = new AuthUiState(AuthStatus.SIGNED_OUT);
        homeState = new HomeUiState();
        homeIds.clear();
        homeNames.clear();
        selectedHomeId = null;
        commandMessage = null;
        notifyListeners();
    }

    public void addHome(String homeId) {
        try {
            String trimmed = homeId.trim();
            List<String> ids = homeIdStore.add(trimmed);
            homeIds.clear();
            homeIds.addAll(ids);
            homeNames.putIfAbsent(trimmed, trimmed);
            selectHome(trimmed);
        } catch (IllegalArgumentException error) {
            homeState = new HomeUiState(LoadStatus.ERROR, error.getMessage());
            notifyListeners();
        }
    }

    public void removeSelectedHome() {
        if (selectedHomeId == null) return;
        String selected = selectedHomeId;
        cancelHomeSubscription();
        List<String> ids = homeIdStore.remove(selected);
        homeIds.clear();
        homeIds.addAll(ids);
        homeNames.remove(selected);
        selectedHomeId = null;
        homeState = new HomeUiState(LoadStatus.EMPTY, labels.pressAvatar);
        notifyListeners();
        if (!ids.isEmpty()) {
            selectHome(ids.get(0));
        }
    }

    public void selectHome(String homeId) {
        AuthUser user = authState.user;
        if (user == null) return;
        if (!homeIds.contains(homeId)) return;
        cancelHomeSubscription();
        selectedHomeId = homeId;
        if (homeRepository != null) {
            homeSubscription = homeRepository.observe(homeId, user.uid, state -> {
                homeState = state;
                notifyListeners();
            });
        } else {
            notifyListeners();
        }
    }

    public void sendCommand(String nodeId, String commandType) {
        AuthUser user = authState.user;
        if (user == null || selectedHomeId == null) return;
        String homeId = selectedHomeId;
        String role = homeState.snapshot != null ? homeState.snapshot.home.role : "";
        if (ACCESS_COMMANDS.contains(commandType) && !"access_admin".equals(role)) {
            commandMessage = labels.accessRequiresAdmin;
            notifyListeners();
            return;
        }
        commandMessage = labels.submitting;
        notifyListeners();
        try {
            if (commandRepository != null) {
                commandRepository.create(user.uid, homeId, nodeId, commandType, (requestId, error) -> {
                    commandMessage = error == null
                            ? String.format(Locale.ROOT, labels.commandSubmittedFormat,
                                    requestId == null ? "" : requestId)
                            : error.message;
                    notifyListeners();
                });
            }
        } catch (IllegalArgumentException error) {
            commandMessage = error.getMessage();
            notifyListeners();
        }
    }

    /**
     * Tạo phòng mới trong nhà đang chọn. Không cần đợi callback để cập nhật UI —
     * {@code homeRepository.observe(...)} sẽ tự đẩy HomeUiState mới khi Firebase
     * báo có thay đổi (đúng cơ chế realtime), MainFragment không cần tự thêm
     * phòng vào danh sách cục bộ.
     */
    public void addRoom(String label) {
        if (authState.user == null) {
            commandMessage = labels.needSigninCreateRoom;
            notifyListeners();
            return;
        }
        if (selectedHomeId == null) {
            commandMessage = labels.noHomeCreateRoom;
            notifyListeners();
            return;
        }
        if (homeState.snapshot == null) {
            commandMessage = String.format(Locale.ROOT, labels.noReadPermissionCreateRoom, selectedHomeId);
            notifyListeners();
            return;
        }
        String role = homeState.snapshot.home.role;
        if (!"device_admin".equals(role) && !"gateway_service".equals(role)) {
            commandMessage = labels.needAdminCreateRoom;
            notifyListeners();
            return;
        }
        if (roomRepository == null) {
            commandMessage = labels.firebaseNotReadyCreateRoom;
            notifyListeners();
            return;
        }
        commandMessage = labels.creatingRoom;
        notifyListeners();
        try {
            roomRepository.create(selectedHomeId, label, (roomId, error) -> {
                commandMessage = error == null
                        ? String.format(Locale.ROOT, labels.roomCreatedFormat, label == null ? "" : label.trim())
                        : String.format(Locale.ROOT, labels.roomCreateFailedFormat, error.message);
                notifyListeners();
            });
        } catch (IllegalArgumentException error) {
            commandMessage = String.format(Locale.ROOT, labels.roomCreateFailedFormat, error.getMessage());
            notifyListeners();
        }
    }


    public void deleteRoom(String roomId) {
        if (!canManageDevices(labels.verbDeleteRoom)) return;
        if (roomId == null || roomId.trim().isEmpty()) {
            commandMessage = labels.noRoomSelected;
            notifyListeners();
            return;
        }
        RoomSummary target = null;
        if (homeState.snapshot != null) {
            for (RoomSummary room : homeState.snapshot.rooms) {
                if (room.roomId.equals(roomId)) target = room;
            }
        }
        if (target == null) {
            commandMessage = labels.roomNotLoaded;
            notifyListeners();
            return;
        }
        if (!target.nodeIds.isEmpty()) {
            commandMessage = labels.deleteDevicesFirst;
            notifyListeners();
            return;
        }
        if (roomRepository == null) {
            commandMessage = labels.firebaseNotReadyDeleteRoom;
            notifyListeners();
            return;
        }
        String roomLabel = target.label;
        commandMessage = labels.deletingRoom;
        notifyListeners();
        try {
            roomRepository.delete(selectedHomeId, roomId, (deletedRoomId, error) -> {
                commandMessage = error == null
                        ? String.format(Locale.ROOT, labels.roomDeletedFormat, roomLabel)
                        : String.format(Locale.ROOT, labels.roomDeleteFailedFormat, error.message);
                notifyListeners();
            });
        } catch (IllegalArgumentException error) {
            commandMessage = String.format(Locale.ROOT, labels.roomDeleteFailedFormat, error.getMessage());
            notifyListeners();
        }
    }

    public void addDevice(String label, String roomId, String nodeType) {
        if (!canManageDevices(labels.verbAddDevice)) return;
        if (deviceRepository == null) {
            commandMessage = labels.firebaseNotReadyAddDevice;
            notifyListeners();
            return;
        }
        commandMessage = labels.addingDevice;
        notifyListeners();
        try {
            deviceRepository.create(selectedHomeId, roomId, label, nodeType, (nodeId, error) -> {
                commandMessage = error == null
                        ? String.format(Locale.ROOT, labels.deviceAddedFormat, label == null ? "" : label.trim())
                        : String.format(Locale.ROOT, labels.deviceAddFailedFormat, error.message);
                notifyListeners();
            });
        } catch (IllegalArgumentException error) {
            commandMessage = String.format(Locale.ROOT, labels.deviceAddFailedFormat, error.getMessage());
            notifyListeners();
        }
    }

    public void deleteDevice(String nodeId, String label) {
        if (!canManageDevices(labels.verbDeleteDevice)) return;
        if (deviceRepository == null) {
            commandMessage = labels.firebaseNotReadyDeleteDevice;
            notifyListeners();
            return;
        }
        commandMessage = labels.deletingDevice;
        notifyListeners();
        try {
            deviceRepository.delete(selectedHomeId, nodeId, (deletedNodeId, error) -> {
                commandMessage = error == null
                        ? String.format(Locale.ROOT, labels.deviceDeletedFormat,
                                label == null ? deletedNodeId : label)
                        : String.format(Locale.ROOT, labels.deviceDeleteFailedFormat, error.message);
                notifyListeners();
            });
        } catch (IllegalArgumentException error) {
            commandMessage = String.format(Locale.ROOT, labels.deviceDeleteFailedFormat, error.getMessage());
            notifyListeners();
        }
    }

    public void saveRoomCamera(String roomId, String rtspUrl, CameraActionCallback callback) {
        if (!canActOnRoomCamera(roomId, callback)) return;

        commandMessage = labels.savingCamera;
        notifyListeners();
        try {
            roomCameraRepository.save(selectedHomeId, roomId, authState.user.uid, rtspUrl, error -> {
                if (error == null) {
                    commandMessage = labels.cameraSaved;
                    notifyListeners();
                    notifyCameraAction(callback, null);
                } else {
                    failCameraAction(callback, labels.cameraSaveFailed);
                }
            });
        } catch (IllegalArgumentException error) {
            failCameraAction(callback, labels.cameraSaveFailed);
        }
    }

    public void removeRoomCamera(String roomId, CameraActionCallback callback) {
        if (!canActOnRoomCamera(roomId, callback)) return;
        if (homeState.snapshot.cameraForRoom(roomId) == null) {
            failCameraAction(callback, labels.cameraNotConfigured);
            return;
        }

        commandMessage = labels.removingCamera;
        notifyListeners();
        try {
            roomCameraRepository.delete(selectedHomeId, roomId, error -> {
                if (error == null) {
                    commandMessage = labels.cameraRemoved;
                    notifyListeners();
                    notifyCameraAction(callback, null);
                } else {
                    failCameraAction(callback, labels.cameraRemoveFailed);
                }
            });
        } catch (IllegalArgumentException error) {
            failCameraAction(callback, labels.cameraRemoveFailed);
        }
    }

    private boolean canActOnRoomCamera(String roomId, CameraActionCallback callback) {
        if (authState.user == null) {
            failCameraAction(callback, labels.needSigninCamera);
            return false;
        }
        if (selectedHomeId == null) {
            failCameraAction(callback, labels.noHomeCamera);
            return false;
        }
        if (homeState.snapshot == null) {
            failCameraAction(callback, labels.homeNotLoadedCamera);
            return false;
        }
        if (!hasExactRoom(roomId)) {
            failCameraAction(callback, labels.roomNotLoaded);
            return false;
        }
        if (!RoomCameraAccess.canConfigure(homeState.snapshot.home.role)) {
            failCameraAction(callback, labels.needAdminCamera);
            return false;
        }
        if (roomCameraRepository == null) {
            failCameraAction(callback, labels.firebaseNotReadyCamera);
            return false;
        }
        return true;
    }

    private boolean hasExactRoom(String roomId) {
        if (roomId == null) return false;
        for (RoomSummary room : homeState.snapshot.rooms) {
            if (roomId.equals(room.roomId)) return true;
        }
        return false;
    }

    private void failCameraAction(CameraActionCallback callback, String errorMessage) {
        commandMessage = errorMessage;
        notifyListeners();
        notifyCameraAction(callback, errorMessage);
    }

    private void notifyCameraAction(CameraActionCallback callback, String errorMessage) {
        if (callback != null) callback.onResult(errorMessage);
    }

    private boolean canManageDevices(String actionLabel) {
        if (authState.user == null) {
            commandMessage = String.format(Locale.ROOT, labels.needSigninActionFormat, actionLabel);
            notifyListeners();
            return false;
        }
        if (selectedHomeId == null) {
            commandMessage = String.format(Locale.ROOT, labels.noHomeActionFormat, actionLabel);
            notifyListeners();
            return false;
        }
        if (homeState.snapshot == null) {
            commandMessage = String.format(Locale.ROOT, labels.noReadPermissionActionFormat,
                    actionLabel, selectedHomeId);
            notifyListeners();
            return false;
        }
        String role = homeState.snapshot.home.role;
        if (!"device_admin".equals(role) && !"gateway_service".equals(role)) {
            commandMessage = String.format(Locale.ROOT, labels.needAdminActionFormat, actionLabel);
            notifyListeners();
            return false;
        }
        return true;
    }

    public void createHome(String name, String type, String address, HomeActionCallback callback) {
        if (homeManagementRepository == null) {
            callback.onResult(null, labels.backendNotReady);
            return;
        }
        commandMessage = labels.creatingHome;
        notifyListeners();
        homeManagementRepository.createHome(name, type, address, (result, errorMessage) -> {
            if (errorMessage != null) {
                commandMessage = String.format(Locale.ROOT, labels.homeCreateFailedFormat, errorMessage);
                notifyListeners();
                callback.onResult(null, commandMessage);
                return;
            }
            String homeId = result == null ? null : result.homeId;
            if (homeId == null || homeId.trim().isEmpty()) {
                commandMessage = labels.backendNoHomeId;
                notifyListeners();
                callback.onResult(null, commandMessage);
                return;
            }
            rememberAndSelectHome(homeId, result.displayName);
            commandMessage = String.format(Locale.ROOT, labels.homeCreatedFormat,
                    result.displayName == null ? homeId : result.displayName);
            notifyListeners();
            callback.onResult(homeId, null);
        });
    }

    public void createInvite(String homeId, HomeActionCallback callback) {
        if (homeManagementRepository == null) {
            callback.onResult(null, labels.backendNotReady);
            return;
        }
        String targetHomeId = homeId == null || homeId.trim().isEmpty() ? selectedHomeId : homeId.trim();
        if (targetHomeId == null || targetHomeId.trim().isEmpty()) {
            callback.onResult(null, labels.noHomeSelectedInvite);
            return;
        }
        commandMessage = labels.creatingInvite;
        notifyListeners();
        homeManagementRepository.createInvite(targetHomeId, (result, errorMessage) -> {
            if (errorMessage != null) {
                commandMessage = String.format(Locale.ROOT, labels.inviteCreateFailedFormat, errorMessage);
                notifyListeners();
                callback.onResult(null, commandMessage);
                return;
            }
            String code = result == null ? null : result.inviteCode;
            commandMessage = code == null ? labels.inviteCreated
                    : String.format(Locale.ROOT, labels.inviteCodeFormat, code);
            notifyListeners();
            callback.onResult(code, null);
        });
    }

    public void redeemInvite(String code, HomeActionCallback callback) {
        if (homeManagementRepository == null) {
            callback.onResult(null, labels.backendNotReady);
            return;
        }
        commandMessage = labels.joiningHome;
        notifyListeners();
        homeManagementRepository.redeemInvite(code, (result, errorMessage) -> {
            if (errorMessage != null) {
                commandMessage = String.format(Locale.ROOT, labels.joinHomeFailedFormat, errorMessage);
                notifyListeners();
                callback.onResult(null, commandMessage);
                return;
            }
            String homeId = result == null ? null : result.homeId;
            if (homeId == null || homeId.trim().isEmpty()) {
                commandMessage = labels.backendNoHomeId;
                notifyListeners();
                callback.onResult(null, commandMessage);
                return;
            }
            rememberAndSelectHome(homeId, result.displayName);
            commandMessage = String.format(Locale.ROOT, labels.homeJoinedFormat,
                    result.displayName == null ? homeId : result.displayName);
            notifyListeners();
            callback.onResult(homeId, null);
        });
    }


    public void deleteSelectedOwnedHome(HomeActionCallback callback) {
        if (homeManagementRepository == null) {
            callback.onResult(null, labels.backendNotReady);
            return;
        }
        String homeId = selectedHomeId;
        if (homeId == null || homeId.trim().isEmpty()) {
            callback.onResult(null, labels.noHomeSelectedDelete);
            return;
        }
        commandMessage = labels.deletingHome;
        notifyListeners();
        homeManagementRepository.deleteOwnedHome(homeId, (result, errorMessage) -> {
            if (errorMessage != null) {
                commandMessage = String.format(Locale.ROOT, labels.homeDeleteFailedFormat, errorMessage);
                notifyListeners();
                callback.onResult(null, commandMessage);
                return;
            }
            String deletedHomeId = result == null || result.homeId == null ? homeId : result.homeId;
            forgetHome(deletedHomeId);
            commandMessage = String.format(Locale.ROOT, labels.homeDeletedFormat,
                    result == null || result.displayName == null ? deletedHomeId : result.displayName);
            notifyListeners();
            callback.onResult(deletedHomeId, null);
        });
    }

    private void forgetHome(String homeId) {
        boolean deletingSelected = homeId != null && homeId.equals(selectedHomeId);
        if (deletingSelected) cancelHomeSubscription();
        List<String> ids = homeIdStore.remove(homeId);
        homeIds.clear();
        homeIds.addAll(ids);
        homeNames.remove(homeId);
        if (!deletingSelected) return;
        selectedHomeId = null;
        homeState = new HomeUiState(LoadStatus.EMPTY, labels.pressAvatar);
        if (!ids.isEmpty()) {
            selectHome(ids.get(0));
        }
    }

    private void rememberAndSelectHome(String homeId) {
        rememberAndSelectHome(homeId, null);
    }

    private void rememberAndSelectHome(String homeId, String displayName) {
        String trimmed = homeId.trim();
        List<String> ids = homeIdStore.add(trimmed);
        homeIds.clear();
        homeIds.addAll(ids);
        if (displayName != null && !displayName.trim().isEmpty()) {
            homeNames.put(trimmed, displayName.trim());
        } else {
            homeNames.putIfAbsent(trimmed, trimmed);
        }
        selectHome(trimmed);
    }

    private String displayNameForHome(String homeId) {
        String displayName = homeNames.get(homeId);
        return displayName == null || displayName.trim().isEmpty() ? homeId : displayName;
    }

    public void clearCommandMessage() {
        commandMessage = null;
    }

    public void close() {
        cancelHomeSubscription();
    }

    private void cancelHomeSubscription() {
        if (homeSubscription != null) {
            homeSubscription.cancel();
            homeSubscription = null;
        }
    }

    private void cancelUserHomesSubscription() {
        if (userHomesSubscription != null) {
            userHomesSubscription.cancel();
            userHomesSubscription = null;
        }
    }

    private void observeUserHomes(AuthUser user) {
        cancelUserHomesSubscription();
        if (userHomesRepository == null) return;
        userHomesSubscription = userHomesRepository.observe(user.uid, remoteHomes -> {
            boolean changed = false;
            ArrayList<String> remoteIds = new ArrayList<>();
            for (HomeListItem home : remoteHomes) {
                remoteIds.add(home.homeId);
                homeNames.put(home.homeId, home.name);
                if (!homeIds.contains(home.homeId)) {
                    homeIdStore.add(home.homeId);
                    changed = true;
                }
            }
            if (changed) {
                homeIds.clear();
                homeIds.addAll(homeIdStore.load());
            }
            if (!remoteIds.isEmpty() && (selectedHomeId == null || !remoteIds.contains(selectedHomeId))) {
                selectHome(remoteIds.get(0));
            } else {
                notifyListeners();
            }
        });
    }

    private void handleAuthResult(AuthResult result) {
        if (result instanceof AuthResult.Success) {
            onAuthenticated(((AuthResult.Success) result).user);
        } else if (result instanceof AuthResult.Failure) {
            authState = new AuthUiState(AuthStatus.ERROR, null, ((AuthResult.Failure) result).message);
            notifyListeners();
        }
    }

    private void onAuthenticated(AuthUser user) {
        authState = new AuthUiState(AuthStatus.SIGNED_IN, user, null);
        PushTokenRegistrar.registerCurrentUser(applicationContext);
        observeUserHomes(user);
        if (homeIds.isEmpty()) {
            homeState = new HomeUiState(LoadStatus.EMPTY, labels.pressAvatar);
            notifyListeners();
        } else {
            selectHome(homeIds.get(0));
        }
    }

    /**
     * All user-facing strings used when composing command and status messages,
     * resolved from resources. Kept as a plain holder so the messages can be
     * built without an Android Context (JVM tests use {@link #defaults()}).
     */
    public static final class Labels {
        public final String firebaseNotReady;
        public final String googleNotConfigured;
        public final String fbNoToken;
        public final String pressAvatar;
        public final String accessRequiresAdmin;
        public final String submitting;
        public final String commandSubmittedFormat;
        public final String needSigninCreateRoom;
        public final String noHomeCreateRoom;
        public final String noReadPermissionCreateRoom;
        public final String needAdminCreateRoom;
        public final String firebaseNotReadyCreateRoom;
        public final String creatingRoom;
        public final String roomCreatedFormat;
        public final String roomCreateFailedFormat;
        public final String noRoomSelected;
        public final String roomNotLoaded;
        public final String deleteDevicesFirst;
        public final String firebaseNotReadyDeleteRoom;
        public final String deletingRoom;
        public final String roomDeletedFormat;
        public final String roomDeleteFailedFormat;
        public final String firebaseNotReadyAddDevice;
        public final String addingDevice;
        public final String deviceAddedFormat;
        public final String deviceAddFailedFormat;
        public final String firebaseNotReadyDeleteDevice;
        public final String deletingDevice;
        public final String deviceDeletedFormat;
        public final String deviceDeleteFailedFormat;
        public final String savingCamera;
        public final String cameraSaved;
        public final String cameraSaveFailed;
        public final String removingCamera;
        public final String cameraRemoved;
        public final String cameraRemoveFailed;
        public final String cameraNotConfigured;
        public final String needSigninCamera;
        public final String noHomeCamera;
        public final String homeNotLoadedCamera;
        public final String needAdminCamera;
        public final String firebaseNotReadyCamera;
        public final String needSigninActionFormat;
        public final String noHomeActionFormat;
        public final String noReadPermissionActionFormat;
        public final String needAdminActionFormat;
        public final String verbDeleteRoom;
        public final String verbAddDevice;
        public final String verbDeleteDevice;
        public final String backendNotReady;
        public final String creatingHome;
        public final String homeCreateFailedFormat;
        public final String backendNoHomeId;
        public final String homeCreatedFormat;
        public final String noHomeSelectedInvite;
        public final String creatingInvite;
        public final String inviteCreateFailedFormat;
        public final String inviteCreated;
        public final String inviteCodeFormat;
        public final String joiningHome;
        public final String joinHomeFailedFormat;
        public final String homeJoinedFormat;
        public final String noHomeSelectedDelete;
        public final String deletingHome;
        public final String homeDeleteFailedFormat;
        public final String homeDeletedFormat;

        private Labels(String firebaseNotReady, String googleNotConfigured, String fbNoToken,
                       String pressAvatar, String accessRequiresAdmin, String submitting,
                       String commandSubmittedFormat, String needSigninCreateRoom,
                       String noHomeCreateRoom, String noReadPermissionCreateRoom,
                       String needAdminCreateRoom, String firebaseNotReadyCreateRoom,
                       String creatingRoom, String roomCreatedFormat, String roomCreateFailedFormat,
                       String noRoomSelected, String roomNotLoaded, String deleteDevicesFirst,
                       String firebaseNotReadyDeleteRoom, String deletingRoom,
                       String roomDeletedFormat, String roomDeleteFailedFormat,
                       String firebaseNotReadyAddDevice, String addingDevice,
                       String deviceAddedFormat, String deviceAddFailedFormat,
                       String firebaseNotReadyDeleteDevice, String deletingDevice,
                       String deviceDeletedFormat, String deviceDeleteFailedFormat,
                       String savingCamera, String cameraSaved, String cameraSaveFailed,
                       String removingCamera, String cameraRemoved, String cameraRemoveFailed,
                       String cameraNotConfigured, String needSigninCamera, String noHomeCamera,
                       String homeNotLoadedCamera, String needAdminCamera,
                       String firebaseNotReadyCamera, String needSigninActionFormat,
                       String noHomeActionFormat, String noReadPermissionActionFormat,
                       String needAdminActionFormat, String verbDeleteRoom, String verbAddDevice,
                       String verbDeleteDevice, String backendNotReady, String creatingHome,
                       String homeCreateFailedFormat, String backendNoHomeId,
                       String homeCreatedFormat, String noHomeSelectedInvite, String creatingInvite,
                       String inviteCreateFailedFormat, String inviteCreated,
                       String inviteCodeFormat, String joiningHome, String joinHomeFailedFormat,
                       String homeJoinedFormat, String noHomeSelectedDelete, String deletingHome,
                       String homeDeleteFailedFormat, String homeDeletedFormat) {
            this.firebaseNotReady = firebaseNotReady;
            this.googleNotConfigured = googleNotConfigured;
            this.fbNoToken = fbNoToken;
            this.pressAvatar = pressAvatar;
            this.accessRequiresAdmin = accessRequiresAdmin;
            this.submitting = submitting;
            this.commandSubmittedFormat = commandSubmittedFormat;
            this.needSigninCreateRoom = needSigninCreateRoom;
            this.noHomeCreateRoom = noHomeCreateRoom;
            this.noReadPermissionCreateRoom = noReadPermissionCreateRoom;
            this.needAdminCreateRoom = needAdminCreateRoom;
            this.firebaseNotReadyCreateRoom = firebaseNotReadyCreateRoom;
            this.creatingRoom = creatingRoom;
            this.roomCreatedFormat = roomCreatedFormat;
            this.roomCreateFailedFormat = roomCreateFailedFormat;
            this.noRoomSelected = noRoomSelected;
            this.roomNotLoaded = roomNotLoaded;
            this.deleteDevicesFirst = deleteDevicesFirst;
            this.firebaseNotReadyDeleteRoom = firebaseNotReadyDeleteRoom;
            this.deletingRoom = deletingRoom;
            this.roomDeletedFormat = roomDeletedFormat;
            this.roomDeleteFailedFormat = roomDeleteFailedFormat;
            this.firebaseNotReadyAddDevice = firebaseNotReadyAddDevice;
            this.addingDevice = addingDevice;
            this.deviceAddedFormat = deviceAddedFormat;
            this.deviceAddFailedFormat = deviceAddFailedFormat;
            this.firebaseNotReadyDeleteDevice = firebaseNotReadyDeleteDevice;
            this.deletingDevice = deletingDevice;
            this.deviceDeletedFormat = deviceDeletedFormat;
            this.deviceDeleteFailedFormat = deviceDeleteFailedFormat;
            this.savingCamera = savingCamera;
            this.cameraSaved = cameraSaved;
            this.cameraSaveFailed = cameraSaveFailed;
            this.removingCamera = removingCamera;
            this.cameraRemoved = cameraRemoved;
            this.cameraRemoveFailed = cameraRemoveFailed;
            this.cameraNotConfigured = cameraNotConfigured;
            this.needSigninCamera = needSigninCamera;
            this.noHomeCamera = noHomeCamera;
            this.homeNotLoadedCamera = homeNotLoadedCamera;
            this.needAdminCamera = needAdminCamera;
            this.firebaseNotReadyCamera = firebaseNotReadyCamera;
            this.needSigninActionFormat = needSigninActionFormat;
            this.noHomeActionFormat = noHomeActionFormat;
            this.noReadPermissionActionFormat = noReadPermissionActionFormat;
            this.needAdminActionFormat = needAdminActionFormat;
            this.verbDeleteRoom = verbDeleteRoom;
            this.verbAddDevice = verbAddDevice;
            this.verbDeleteDevice = verbDeleteDevice;
            this.backendNotReady = backendNotReady;
            this.creatingHome = creatingHome;
            this.homeCreateFailedFormat = homeCreateFailedFormat;
            this.backendNoHomeId = backendNoHomeId;
            this.homeCreatedFormat = homeCreatedFormat;
            this.noHomeSelectedInvite = noHomeSelectedInvite;
            this.creatingInvite = creatingInvite;
            this.inviteCreateFailedFormat = inviteCreateFailedFormat;
            this.inviteCreated = inviteCreated;
            this.inviteCodeFormat = inviteCodeFormat;
            this.joiningHome = joiningHome;
            this.joinHomeFailedFormat = joinHomeFailedFormat;
            this.homeJoinedFormat = homeJoinedFormat;
            this.noHomeSelectedDelete = noHomeSelectedDelete;
            this.deletingHome = deletingHome;
            this.homeDeleteFailedFormat = homeDeleteFailedFormat;
            this.homeDeletedFormat = homeDeletedFormat;
        }

        /** Strings resolved from the app resources (use this in production paths). */
        public static Labels from(Context context) {
            return new Labels(
                    context.getString(R.string.ctrl_firebase_not_ready),
                    context.getString(R.string.ctrl_google_not_configured),
                    context.getString(R.string.ctrl_fb_no_token),
                    context.getString(R.string.ctrl_press_avatar),
                    context.getString(R.string.ctrl_access_requires_admin),
                    context.getString(R.string.ctrl_submitting),
                    context.getString(R.string.ctrl_command_submitted_format),
                    context.getString(R.string.ctrl_need_signin_create_room),
                    context.getString(R.string.ctrl_no_home_create_room),
                    context.getString(R.string.ctrl_no_read_permission_create_room),
                    context.getString(R.string.ctrl_need_admin_create_room),
                    context.getString(R.string.ctrl_firebase_not_ready_create_room),
                    context.getString(R.string.ctrl_creating_room),
                    context.getString(R.string.ctrl_room_created_format),
                    context.getString(R.string.ctrl_room_create_failed_format),
                    context.getString(R.string.ctrl_no_room_selected),
                    context.getString(R.string.ctrl_room_not_loaded),
                    context.getString(R.string.ctrl_delete_devices_first),
                    context.getString(R.string.ctrl_firebase_not_ready_delete_room),
                    context.getString(R.string.ctrl_deleting_room),
                    context.getString(R.string.ctrl_room_deleted_format),
                    context.getString(R.string.ctrl_room_delete_failed_format),
                    context.getString(R.string.ctrl_firebase_not_ready_add_device),
                    context.getString(R.string.ctrl_adding_device),
                    context.getString(R.string.ctrl_device_added_format),
                    context.getString(R.string.ctrl_device_add_failed_format),
                    context.getString(R.string.ctrl_firebase_not_ready_delete_device),
                    context.getString(R.string.ctrl_deleting_device),
                    context.getString(R.string.ctrl_device_deleted_format),
                    context.getString(R.string.ctrl_device_delete_failed_format),
                    context.getString(R.string.ctrl_saving_camera),
                    context.getString(R.string.ctrl_camera_saved),
                    context.getString(R.string.ctrl_camera_save_failed),
                    context.getString(R.string.ctrl_removing_camera),
                    context.getString(R.string.ctrl_camera_removed),
                    context.getString(R.string.ctrl_camera_remove_failed),
                    context.getString(R.string.ctrl_camera_not_configured),
                    context.getString(R.string.ctrl_need_signin_camera),
                    context.getString(R.string.ctrl_no_home_camera),
                    context.getString(R.string.ctrl_home_not_loaded_camera),
                    context.getString(R.string.ctrl_need_admin_camera),
                    context.getString(R.string.ctrl_firebase_not_ready_camera),
                    context.getString(R.string.ctrl_need_signin_action_format),
                    context.getString(R.string.ctrl_no_home_action_format),
                    context.getString(R.string.ctrl_no_read_permission_action_format),
                    context.getString(R.string.ctrl_need_admin_action_format),
                    context.getString(R.string.action_verb_delete_room),
                    context.getString(R.string.action_verb_add_device),
                    context.getString(R.string.action_verb_delete_device),
                    context.getString(R.string.ctrl_backend_not_ready),
                    context.getString(R.string.ctrl_creating_home),
                    context.getString(R.string.ctrl_home_create_failed_format),
                    context.getString(R.string.ctrl_backend_no_home_id),
                    context.getString(R.string.ctrl_home_created_format),
                    context.getString(R.string.repo_no_home_selected_invite),
                    context.getString(R.string.ctrl_creating_invite),
                    context.getString(R.string.ctrl_invite_create_failed_format),
                    context.getString(R.string.ctrl_invite_created),
                    context.getString(R.string.ctrl_invite_code_format),
                    context.getString(R.string.ctrl_joining_home),
                    context.getString(R.string.ctrl_join_home_failed_format),
                    context.getString(R.string.ctrl_home_joined_format),
                    context.getString(R.string.repo_no_home_selected_delete),
                    context.getString(R.string.ctrl_deleting_home),
                    context.getString(R.string.ctrl_home_delete_failed_format),
                    context.getString(R.string.ctrl_home_deleted_format));
        }

        /** Vietnamese defaults used when no Context is available (JVM tests). */
        static Labels defaults() {
            return new Labels(
                    "Firebase chưa sẵn sàng. Kiểm tra cấu hình project/API key.",
                    "Chưa cấu hình đăng nhập Google. Đặt GOOGLE_WEB_CLIENT_ID trong gradle.properties (xem CONFIG_REQUIRED.md).",
                    "Facebook không trả về access token hợp lệ.",
                    "Nhấn avatar để tạo hoặc tham gia nhà",
                    "Lệnh mở khoá yêu cầu vai trò access_admin",
                    "Đang gửi yêu cầu…",
                    "Đã gửi yêu cầu lệnh %1$s cho gateway phê duyệt",
                    "Bạn cần đăng nhập trước khi tạo phòng",
                    "Chưa chọn Home ID nên chưa thể tạo phòng",
                    "Chưa thể tạo phòng vì tài khoản chưa có quyền đọc nhà %1$s",
                    "Tài khoản cần quyền device_admin để tạo phòng",
                    "Firebase chưa sẵn sàng nên chưa thể tạo phòng",
                    "Đang tạo phòng…",
                    "Đã tạo phòng %1$s",
                    "Không tạo được phòng: %1$s",
                    "Chưa chọn phòng để xóa",
                    "Phòng không tồn tại hoặc chưa được tải",
                    "Xóa thiết bị trong phòng trước khi xóa phòng",
                    "Firebase chưa sẵn sàng nên chưa thể xóa phòng",
                    "Đang xóa phòng…",
                    "Đã xóa phòng %1$s",
                    "Không xóa được phòng: %1$s",
                    "Firebase chưa sẵn sàng nên chưa thể thêm thiết bị",
                    "Đang thêm thiết bị…",
                    "Đã thêm thiết bị %1$s",
                    "Không thêm được thiết bị: %1$s",
                    "Firebase chưa sẵn sàng nên chưa thể xóa thiết bị",
                    "Đang xóa thiết bị…",
                    "Đã xóa thiết bị %1$s",
                    "Không xóa được thiết bị: %1$s",
                    "Đang lưu cấu hình camera…",
                    "Đã lưu cấu hình camera",
                    "Không thể lưu cấu hình camera",
                    "Đang xóa cấu hình camera…",
                    "Đã xóa cấu hình camera",
                    "Không thể xóa cấu hình camera",
                    "Camera chưa được cấu hình cho phòng này",
                    "Bạn cần đăng nhập trước khi cấu hình camera",
                    "Chưa chọn Home ID nên chưa thể cấu hình camera",
                    "Chưa thể cấu hình camera vì nhà chưa được tải",
                    "Tài khoản cần quyền device_admin để cấu hình camera",
                    "Firebase chưa sẵn sàng nên chưa thể cấu hình camera",
                    "Bạn cần đăng nhập trước khi %1$s",
                    "Chưa chọn Home ID nên chưa thể %1$s",
                    "Chưa thể %1$s vì tài khoản chưa có quyền đọc nhà %2$s",
                    "Tài khoản cần quyền device_admin để %1$s",
                    "xóa phòng",
                    "thêm thiết bị",
                    "xóa thiết bị",
                    "Backend quản lý nhà chưa sẵn sàng",
                    "Đang tạo nhà…",
                    "Không tạo được nhà: %1$s",
                    "Backend không trả về Home ID",
                    "Đã tạo nhà %1$s",
                    "Chưa chọn nhà để tạo mã mời",
                    "Đang tạo mã mời…",
                    "Không tạo được mã mời: %1$s",
                    "Đã tạo mã mời",
                    "Mã mời: %1$s",
                    "Đang tham gia nhà…",
                    "Không tham gia được nhà: %1$s",
                    "Đã tham gia nhà %1$s",
                    "Chưa chọn nhà để xóa",
                    "Đang xóa nhà…",
                    "Không xóa được nhà: %1$s",
                    "Đã xóa nhà %1$s");
        }
    }
}
