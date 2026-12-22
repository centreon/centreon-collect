-- Proves that 70-lua.so runs a script: init() leaves a marker file.
function init(conf)
  local f = assert(io.open("/var/lib/centreon-broker/e2e-test-lua.ok", "w"))
  f:write("ok\n")
  f:close()
end

function write(d)
  return true
end
