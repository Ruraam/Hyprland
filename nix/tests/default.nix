inputs: pkgs:
let
  flake = inputs.self.packages.${pkgs.stdenv.hostPlatform.system};
  hyprland = flake.hyprland-with-tests;
in
{
  tests = pkgs.testers.runNixOSTest {
    name = "hyprland-tests";

    nodes.machine =
      { pkgs, ... }:
      {
        environment.systemPackages = with pkgs; [
          # Programs needed for tests
          jq
          kitty
          wl-clipboard
          xeyes
        ];

        # Enabled by default for some reason
        services.speechd.enable = false;

        environment.variables = {
          "AQ_TRACE" = "1";
          "HYPRLAND_TRACE" = "1";
          "XDG_RUNTIME_DIR" = "/tmp";
          "XDG_CACHE_HOME" = "/tmp";
          "KITTY_CONFIG_DIRECTORY" = "/etc/kitty";
          "LIBGL_ALWAYS_SOFTWARE" = "1";
          "EGL_PLATFORM" = "surfaceless";
        };

        environment.etc."kitty/kitty.conf".text = ''
          confirm_os_window_close 0
          remember_window_size no
          initial_window_width  640
          initial_window_height 400
        '';

        programs.hyprland = {
          enable = true;
          package = hyprland;
          # We don't need portals in this test, so we don't set portalPackage
        };

        # Test configuration
        environment.etc."test.lua".source = "${hyprland}/share/hypr/test.lua";

        # Disable portals
        xdg.portal.enable = pkgs.lib.mkForce false;

        # Autologin root into tty
        services.getty.autologinUser = "alice";

        system.stateVersion = "24.11";

        users.users.alice = {
          isNormalUser = true;
        };

        virtualisation = {
          cores = 4;
          # Might crash with less
          memorySize = 8192;
          resolution = {
            x = 1920;
            y = 1080;
          };

          # Doesn't seem to do much, thought it would fix XWayland crashing
          # No virtual GPU: force the DRM-less headless + EGL surfaceless path.
          qemu.options = [ "-vga none" ];
        };
      };

    testScript = ''
      # Wait for tty to be up
      machine.wait_for_unit("multi-user.target")


      # Run gtests
      print("Running gtests")
      exit_status, _out = machine.execute("su - alice -c 'hyprland_gtests 2>&1 | tee /tmp/gtestslog; exit ''${PIPESTATUS[0]}'")
      machine.execute(f'echo {exit_status} > /tmp/exit_status_gtests')

      # Print logs for visibility in CI
      _, out = machine.execute("cat /tmp/gtestslog")
      print(f"gtests log:\n{out}")

      # Run hyprtester testing framework/suite
      print("Running hyprtester")
      # The software-rendered headless suite exceeds the driver's 15-minute default.
      exit_status, _out = machine.execute("su - alice -c 'hyprtester -b ${hyprland}/bin/Hyprland -c /etc/test.lua -p ${hyprland}/lib/hyprtestplugin.so 2>&1 | tee /tmp/testerlog; exit ''${PIPESTATUS[0]}'", timeout=3600)
      print(f"Hyprtester exited with {exit_status}")

      # Print logs for visibility in CI
      _, out = machine.execute("cat /tmp/testerlog")
      print(f"Hyprtester log:\n{out}")

      # Copy logs to host
      machine.execute('cp "$(find /tmp/hypr -name *.log | head -1)" /tmp/hyprlog')
      machine.execute(f'echo {exit_status} > /tmp/exit_status')
      machine.copy_from_machine("/tmp/gtestslog")
      machine.copy_from_machine("/tmp/testerlog")
      machine.copy_from_machine("/tmp/hyprlog")
      machine.copy_from_machine("/tmp/exit_status")
      machine.copy_from_machine("/tmp/exit_status_gtests")

      # Assert that this VM exercised the DRM-less SHM + surfaceless EGL path.
      _, hyprlog = machine.execute("cat /tmp/hyprlog")
      assert "Running on DRMFD: -1" in hyprlog, "Hyprland unexpectedly opened a DRM device"
      assert "EGL: initializing DRM-less surfaceless display" in hyprlog, "surfaceless EGL path was not selected"
      assert "Acquired SHM buffer" in hyprlog, "Aquamarine did not allocate an SHM swapchain buffer"
      assert "SHM readback verified with" in hyprlog, "GL readback did not verify rendered RGB content"

      # Finally - shutdown
      machine.shutdown()
    '';
  };
}
