package com.example.smart_home_mobile_app.ui.screens;

import android.os.Bundle;
import android.view.View;
import android.widget.TextView;
import android.widget.Toast;

import androidx.annotation.NonNull;
import androidx.annotation.Nullable;
import androidx.appcompat.app.AppCompatDelegate;
import androidx.core.os.LocaleListCompat;
import androidx.fragment.app.Fragment;

import com.example.smart_home_mobile_app.R;
import com.example.smart_home_mobile_app.auth.AuthResult;
import com.example.smart_home_mobile_app.auth.AuthUser;
import com.example.smart_home_mobile_app.ui.MobileDashboardActivity;
import com.example.smart_home_mobile_app.ui.SmartHomeAppController;
import com.google.android.material.dialog.MaterialAlertDialogBuilder;

public class AccountFragment extends Fragment {
    private SmartHomeAppController controller;

    public AccountFragment() {
        super(R.layout.fragment_account);
    }

    @Override
    public void onViewCreated(@NonNull View view, @Nullable Bundle savedInstanceState) {
        super.onViewCreated(view, savedInstanceState);
        MobileDashboardActivity activity = (MobileDashboardActivity) requireActivity();
        controller = activity.getController();

        view.findViewById(R.id.btn_back).setOnClickListener(v -> requireActivity().onBackPressed());
        view.findViewById(R.id.row_manage_homes).setOnClickListener(v -> activity.navigateToManageHomes());
        view.findViewById(R.id.row_qr_provisioning).setOnClickListener(v -> activity.navigateToQrProvisioning());
        view.findViewById(R.id.row_language).setOnClickListener(v -> showLanguagePicker());
        view.findViewById(R.id.btn_link_github).setOnClickListener(v ->
                controller.linkGitHub(activity, result -> {
                    if (!isAdded()) return;
                    int message = result instanceof AuthResult.Success
                            ? R.string.account_github_linked
                            : R.string.account_github_link_failed;
                    Toast.makeText(requireContext(), message, Toast.LENGTH_LONG).show();
                }));
        view.findViewById(R.id.btn_logout).setOnClickListener(v -> controller.logout());

        TextView email = view.findViewById(R.id.tv_account_email);
            AuthUser user = controller.authState().user;
        if (user == null) {
            email.setText(getString(R.string.account_not_signed_in));
        } else {
            email.setText(user.email == null || user.email.trim().isEmpty()
                    ? getString(R.string.account_firebase_user) : user.email);
        }
    }

    /** Per-app language switch (AppCompat backs this on API < 33 as well). */
    private void showLanguagePicker() {
        String[] labels = {getString(R.string.language_vietnamese), getString(R.string.language_english)};
        int current = AppCompatDelegate.getApplicationLocales().isEmpty() ? 0
                : "en".equals(AppCompatDelegate.getApplicationLocales().get(0).getLanguage()) ? 1 : 0;
        new MaterialAlertDialogBuilder(requireContext())
                .setTitle(R.string.language_picker_title)
                .setSingleChoiceItems(labels, current, (dialog, which) -> {
                    dialog.dismiss();
                    LocaleListCompat locales = which == 0
                            ? LocaleListCompat.getEmptyLocaleList()
                            : LocaleListCompat.forLanguageTags("en");
                    AppCompatDelegate.setApplicationLocales(locales);
                })
                .setNegativeButton(android.R.string.cancel, null)
                .show();
    }
}
