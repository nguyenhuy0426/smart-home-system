package com.example.smart_home_mobile_app.ui.screens;

import android.os.Bundle;
import android.os.Handler;
import android.os.Looper;
import android.view.View;
import android.widget.ArrayAdapter;
import android.widget.Spinner;
import android.widget.TextView;

import androidx.annotation.NonNull;
import androidx.annotation.Nullable;
import androidx.activity.result.ActivityResultLauncher;
import androidx.fragment.app.Fragment;

import com.example.smart_home_mobile_app.R;
import com.example.smart_home_mobile_app.data.HomeSnapshot;
import com.example.smart_home_mobile_app.data.QrPairingCodec;
import com.example.smart_home_mobile_app.data.QrPairingCodec.ParsedQrPayload;
import com.example.smart_home_mobile_app.data.RoomSummary;
import com.example.smart_home_mobile_app.repository.QrProvisioningRepository;
import com.example.smart_home_mobile_app.repository.QrProvisioningRepository.ProvisionStatus;
import com.example.smart_home_mobile_app.ui.MobileDashboardActivity;
import com.example.smart_home_mobile_app.ui.SmartHomeAppController;
import com.google.android.material.button.MaterialButton;
import com.google.android.material.textfield.TextInputEditText;
import com.journeyapps.barcodescanner.ScanContract;
import com.journeyapps.barcodescanner.ScanOptions;

import java.util.ArrayList;
import java.util.List;

/**
 * Scans the node's pairing QR (SH1:&lt;TYPE&gt;:&lt;NODEID&gt;:&lt;BASE32_OOB&gt;),
 * collects Wi-Fi credentials and the target room, then writes a provisioning request
 * for the gateway to pick up (see {@link QrProvisioningRepository}).
 */
public class QrProvisioningFragment extends Fragment implements SmartHomeAppController.Listener {

    /** Gateway polls every 3 s and pairs within the 120 s window; leave headroom. */
    private static final long RESULT_TIMEOUT_MS = 150_000L;

    private final ActivityResultLauncher<ScanOptions> scanLauncher =
            registerForActivityResult(new ScanContract(), this::handleScanResult);

    private SmartHomeAppController controller;
    private QrProvisioningRepository repository;
    private final Handler timeoutHandler = new Handler(Looper.getMainLooper());

    private View formCard;
    private TextView nodeInfo;
    private TextView errorText;
    private TextView statusText;
    private TextInputEditText ssidInput;
    private TextInputEditText passwordInput;
    private Spinner roomSpinner;
    private View noRoomsBanner;
    private MaterialButton createRoomButton;
    private MaterialButton submitButton;
    private MaterialButton scanButton;

    private ParsedQrPayload scannedPayload;
    private String scannedQrText;
    private boolean requestInFlight;

    public QrProvisioningFragment() {
        super(R.layout.fragment_qr_provisioning);
    }

    @Override
    public void onViewCreated(@NonNull View view, @Nullable Bundle savedInstanceState) {
        super.onViewCreated(view, savedInstanceState);
        MobileDashboardActivity activity = (MobileDashboardActivity) requireActivity();
        controller = activity.getController();
        repository = new QrProvisioningRepository(controller.provisionDatabase(),
                QrProvisioningRepository.Messages.from(requireContext()));

        formCard = view.findViewById(R.id.card_qr_form);
        nodeInfo = view.findViewById(R.id.tv_qr_node_info);
        errorText = view.findViewById(R.id.tv_qr_error);
        statusText = view.findViewById(R.id.tv_qr_status);
        ssidInput = view.findViewById(R.id.input_qr_ssid);
        passwordInput = view.findViewById(R.id.input_qr_password);
        roomSpinner = view.findViewById(R.id.spinner_qr_room);
        noRoomsBanner = view.findViewById(R.id.layout_qr_no_rooms);
        createRoomButton = view.findViewById(R.id.btn_qr_create_room);
        submitButton = view.findViewById(R.id.btn_qr_submit);
        scanButton = view.findViewById(R.id.btn_qr_scan);

        view.findViewById(R.id.btn_back).setOnClickListener(v -> requireActivity().onBackPressed());
        scanButton.setOnClickListener(v -> launchScanner());
        submitButton.setOnClickListener(v -> submitRequest());
        createRoomButton.setOnClickListener(v -> promptCreateRoom());
        refreshRoomSpinner();
    }

    @Override
    public void onStart() {
        super.onStart();
        controller.addListener(this);
    }

    @Override
    public void onResume() {
        super.onResume();
        refreshRoomSpinner();
    }

    @Override
    public void onStop() {
        controller.removeListener(this);
        super.onStop();
    }

    @Override
    public void onDestroyView() {
        timeoutHandler.removeCallbacksAndMessages(null);
        if (repository != null) repository.cancel();
        super.onDestroyView();
    }

    @Override
    public void onControllerStateChanged() {
        if (!isAdded()) return;
        refreshRoomSpinner();
    }

    private void launchScanner() {
        errorText.setVisibility(View.GONE);
        ScanOptions options = new ScanOptions()
                .setDesiredBarcodeFormats(ScanOptions.QR_CODE)
                .setPrompt(getString(R.string.qr_scan_prompt))
                .setBeepEnabled(false)
                .setOrientationLocked(true);
        scanLauncher.launch(options);
    }

    private void handleScanResult(com.journeyapps.barcodescanner.ScanIntentResult result) {
        if (result.getContents() == null) {
            // User backed out of the scanner; stay on the form silently.
            return;
        }
        String qrText = result.getContents().trim();
        ParsedQrPayload payload = QrPairingCodec.parseQrData(qrText);
        if (payload == null) {
            showLocalError(getString(R.string.qr_error_invalid_qr));
            formCard.setVisibility(View.GONE);
            return;
        }
        scannedQrText = qrText;
        scannedPayload = payload;
        String typeLabel = "ENV".equals(payload.nodeType)
                ? getString(R.string.qr_type_env)
                : getString(R.string.qr_type_acc);
        nodeInfo.setText(getString(R.string.qr_node_info_format, payload.nodeId, typeLabel));
        formCard.setVisibility(View.VISIBLE);
        statusText.setVisibility(View.GONE);
        refreshRoomSpinner();
    }

    private void refreshRoomSpinner() {
        List<RoomSummary> rooms = rooms();
        List<String> labels = new ArrayList<>();
        for (RoomSummary room : rooms) {
            labels.add(room.label);
        }
        ArrayAdapter<String> adapter = new ArrayAdapter<>(
                requireContext(), R.layout.item_spinner_white, labels);
        adapter.setDropDownViewResource(R.layout.item_spinner_white);
        roomSpinner.setAdapter(adapter);

        // A home with no rooms cannot receive a provisioning request, so say so where the
        // user is looking instead of failing silently once they hit Send.
        boolean hasRooms = !rooms.isEmpty();
        roomSpinner.setVisibility(hasRooms ? View.VISIBLE : View.GONE);
        noRoomsBanner.setVisibility(hasRooms ? View.GONE : View.VISIBLE);
        if (!requestInFlight) {
            submitButton.setEnabled(hasRooms);
        }
    }

    private void promptCreateRoom() {
        AddRoomDialogFragment dialog = new AddRoomDialogFragment();
        // The controller writes homes/{homeId}/rooms/{roomId}; the snapshot listener then
        // fires onControllerStateChanged() and repopulates the spinner.
        dialog.setListener(roomName -> controller.addRoom(roomName));
        dialog.show(getChildFragmentManager(), "qr_add_room");
    }

    private List<RoomSummary> rooms() {
        HomeSnapshot snapshot = controller.homeState().snapshot;
        return snapshot == null || snapshot.rooms == null
                ? new ArrayList<>()
                : snapshot.rooms;
    }

    private void submitRequest() {
        errorText.setVisibility(View.GONE);

        if (scannedPayload == null || scannedQrText == null) {
            showLocalError(getString(R.string.qr_error_need_scan));
            return;
        }
        if (controller.authState().user == null) {
            showLocalError(getString(R.string.qr_error_not_signed_in));
            return;
        }
        String homeId = controller.selectedHomeId();
        if (homeId == null || homeId.trim().isEmpty()) {
            showLocalError(getString(R.string.qr_error_no_home));
            return;
        }
        String ssid = ssidInput.getText() == null ? "" : ssidInput.getText().toString();
        String password = passwordInput.getText() == null ? "" : passwordInput.getText().toString();
        if (!QrPairingCodec.isValidSsid(ssid)) {
            showLocalError(getString(R.string.qr_error_ssid));
            return;
        }
        if (!QrPairingCodec.isValidPassword(password)) {
            showLocalError(getString(R.string.qr_error_password));
            return;
        }
        List<RoomSummary> rooms = rooms();
        if (rooms.isEmpty()) {
            showLocalError(getString(R.string.qr_error_no_rooms));
            refreshRoomSpinner();
            return;
        }
        int position = roomSpinner.getSelectedItemPosition();
        if (position < 0 || position >= rooms.size()) {
            showLocalError(getString(R.string.qr_error_room));
            return;
        }
        String roomId = rooms.get(position).roomId;
        if (!QrPairingCodec.isValidRoomId(roomId)) {
            showLocalError(getString(R.string.qr_error_room));
            return;
        }

        requestInFlight = true;
        submitButton.setEnabled(false);
        scanButton.setEnabled(false);
        showStatus(getString(R.string.qr_status_waiting), R.color.sh_info);

        // Fail the request locally if the gateway never claims or completes it.
        timeoutHandler.postDelayed(() -> {
            if (!requestInFlight || !isAdded()) return;
            requestInFlight = false;
            repository.cancel();
            submitButton.setEnabled(true);
            scanButton.setEnabled(true);
            showStatus(getString(R.string.qr_status_timeout), R.color.sh_warning);
        }, RESULT_TIMEOUT_MS);

        String uid = controller.authState().user.uid;
        repository.submit(homeId, uid, scannedQrText, ssid, password, roomId,
                (requestId, errorMessage) -> {
                    if (!isAdded()) return;
                    if (errorMessage != null) {
                        requestInFlight = false;
                        submitButton.setEnabled(true);
                        scanButton.setEnabled(true);
                        showStatus(null, 0);
                        showLocalError(errorMessage);
                    }
                },
                this::renderProvisionStatus);
        // The repository has copied the password to a short-lived char[] for encryption.
        // Clear the UI field immediately; plaintext must not remain in the view hierarchy.
        passwordInput.setText("");
    }

    private void renderProvisionStatus(ProvisionStatus status, String message) {
        if (!isAdded()) return;
        switch (status) {
            case WAITING:
                showStatus(getString(R.string.qr_status_waiting), R.color.sh_info);
                break;
            case PROCESSING:
                showStatus(getString(R.string.qr_status_processing), R.color.sh_info);
                break;
            case SUCCESS:
                finishProvisioning();
                showStatus(getString(R.string.qr_status_success), R.color.sh_success);
                break;
            case FAILED:
            default:
                finishProvisioning();
                showStatus(getString(R.string.qr_status_failed,
                        message == null || message.trim().isEmpty() ? "—" : message),
                        R.color.sh_danger);
                break;
        }
    }

    private void finishProvisioning() {
        requestInFlight = false;
        timeoutHandler.removeCallbacksAndMessages(null);
        submitButton.setEnabled(true);
        scanButton.setEnabled(true);
    }

    private void showStatus(String text, int colorRes) {
        if (text == null) {
            statusText.setVisibility(View.GONE);
            return;
        }
        statusText.setText(text);
        statusText.setTextColor(requireContext().getColor(colorRes));
        statusText.setVisibility(View.VISIBLE);
    }

    private void showLocalError(String message) {
        errorText.setText(message);
        errorText.setVisibility(View.VISIBLE);
    }
}
